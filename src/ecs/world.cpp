module;
#include "EASTL/tuple.h"
#include "EASTL/fixed_vector.h"
#include <thread>
#include <type_traits>
#include <algorithm>
#include <utility>

export module world;
import thread_pool;
import aliases;
import clock;
import entities;
import generics;
import archetypes;

export namespace ecs {

  template <typename WorldType, typename... QueryCs>
  class View;

  template <typename... Archetypes>
  class World {
  public:
    constexpr World() = default;
    static constexpr World create() {
      return World();
    }

  template <typename EntityType, typename... Cs> void spawn(Cs &&...);
  constexpr EntityRegistry& entity_registry() { return ent_registry_; }

  template <typename... QueryCs>
  auto view() {
    return View<World<Archetypes...>, QueryCs...>(*this);
  }

  template <typename WorldType, typename... QueryCs>
  friend class View;

  constexpr usize get_archetype_count() {
    return eastl::tuple_size<decltype(archetypes_)>::value;
  };

  private:
    eastl::tuple<Archetypes...> archetypes_;
    EntityRegistry ent_registry_;
  };
  template <typename... Archetypes>
  template <typename EntityType, typename... Cs>
  void World<Archetypes...>::spawn(Cs &&...components) {
    eastl::apply([&](auto &...archs) {
      bool spawned = false;

      auto try_spawn = [&](auto &arch) {
        using ArchSig = typename std::decay_t<decltype(arch)>::Components;
        using TargetSig = typename EntityType::Components;

        if constexpr (std::is_same_v<ArchSig, TargetSig>) {

          Entity e = entity_registry().next();
          arch.spawn(e, std::forward<Cs>(components)...);
          spawned = true;
        }
      };

      (try_spawn(archs), ...);
    }, archetypes_);
  };

  template <typename WorldType, typename... QueryCs>
  class View {
    WorldType& world_;

    struct ArchetypeContext {
      Entity* entities;
      eastl::tuple<ComponentStorage<QueryCs>*...> component_arrays;
      float dt;
      a_usize* pending_counter;
    };

    struct ChunkJob {
      const ArchetypeContext* ctx;
      usize start;
      usize end;
    };

    template <typename SystemType>
    static void execute_chunk_job(void* raw_payload);

    template <typename Arch, typename Fn>
    void iterate_archetype(Arch& arch, Fn&& fn);

  public:
    explicit View(WorldType& w) : world_(w) {}
    template <typename Fn> void each(Fn&& fn);
    template <typename SystemType> void par_each(float dt);
  };

  template <typename WorldType, typename... QueryCs>
  template <typename SystemType>
  void View<WorldType, QueryCs...>::par_each(float dt) {
    constexpr usize kMaxTotalChunks = 1024;

    usize total_matching_entities = 0;
    eastl::apply([&](auto&... archs) {
      auto count_arch = [&](auto& arch) {
        if constexpr (gen::HasAllComponents<typename std::decay_t<decltype(arch)>::Components, QueryCs...>) {
          total_matching_entities += arch.count;
        }
      };
      (count_arch(archs), ...);
    }, world_.archetypes_);

    if (total_matching_entities == 0) return;

    constexpr usize kMinChunkSize = 64;
    constexpr usize kTargetChunks = 128;
    const usize chunk_size = std::max(kMinChunkSize, (total_matching_entities + kTargetChunks - 1) / kTargetChunks);

    a_usize pending_jobs{0};
    core::JobQueue* local_queue = core::tls_local_queue;

    eastl::fixed_vector<ArchetypeContext, 64, true> contexts;
    eastl::fixed_vector<ChunkJob, kMaxTotalChunks, true> jobs;

    auto build_chunks = [&](auto& arch) {
      if constexpr (gen::HasAllComponents<typename std::decay_t<decltype(arch)>::Components, QueryCs...>) {
        const usize total_entities = arch.count;
        if (total_entities == 0) return;

        contexts.push_back(ArchetypeContext{
          arch.get_entities().data(),
          eastl::make_tuple(&arch.template get_row<QueryCs>()...),
          dt,
          &pending_jobs
        });
        const auto* ctx_ptr = &contexts.back();

        for (usize start = 0; start < total_entities; start += chunk_size) {
          usize end = std::min(start + chunk_size, total_entities);
          jobs.push_back(ChunkJob{ctx_ptr, start, end});
        }
      }
    };

    eastl::apply([&](auto&... archs) {
      (build_chunks(archs), ...);
    }, world_.archetypes_);

    if (jobs.empty()) return;

    pending_jobs.store(jobs.size(), mem_rlx);

    for (auto& job_data : jobs) {
      core::Job job(execute_chunk_job<SystemType>, &job_data);
      if (!core::try_push_local_job(local_queue, job)) {
        execute_chunk_job<SystemType>(&job_data);
      }
    }

    core::notify_workers();

    while (pending_jobs.load(mem_acq) > 0) {
      if (auto job = core::try_pop_local_job(local_queue)) {
        job->execute();
        continue;
      }
      core::cpu_pause();
    }
  }

  template <typename WorldType, typename... QueryCs>
  template <typename SystemType>
  void View<WorldType, QueryCs...>::execute_chunk_job(void* raw_payload) {
    auto* payload = static_cast<ChunkJob*>(raw_payload);
    const auto* ctx = payload->ctx;
    const float dt = ctx->dt;
    const usize start = payload->start;
    const usize end = payload->end;
    Entity* __restrict entities = ctx->entities;

    auto unpack_all = [&](auto&& self, auto&& bound_getters, auto* first_col, auto*... rest_cols) [[msvc::forceinline]] {
      first_col->with_ptrs(first_col->span(), [&](auto* __restrict... ptrs) [[msvc::forceinline]] {
        auto getter = [=](usize idx) [[msvc::forceinline]] {
          return std::remove_pointer_t<decltype(first_col)>::make_ref(idx, ptrs...);
        };
        auto next_getters = eastl::tuple_cat(bound_getters, eastl::make_tuple(getter));
        if constexpr (sizeof...(rest_cols) > 0) {
          self(self, next_getters, rest_cols...);
        } else {
          eastl::apply([&](auto... component_getters) [[msvc::forceinline]] {
            for (usize i = start; i < end; ++i) {
              if constexpr (requires { SystemType::update(entities[i], component_getters(i)..., dt); }) {
                SystemType::update(entities[i], component_getters(i)..., dt);
              } else {
                SystemType::update(component_getters(i)..., dt);
              }
            }
          }, next_getters);
        }
      });
    };

    eastl::apply([&](ComponentStorage<QueryCs>*... raw_cols) [[msvc::forceinline]] {
      unpack_all(unpack_all, eastl::tuple<>{}, raw_cols...);
    }, ctx->component_arrays);

    ctx->pending_counter->fetch_sub(1, mem_rel);
  }

  template <typename WorldType, typename... QueryCs>
  template <typename Fn>
  void View<WorldType, QueryCs...>::each(Fn &&fn) {
    eastl::apply([&](auto &...archs) {
      (iterate_archetype(archs, std::forward<Fn>(fn)), ...);
    }, world_.archetypes_);
  }

  template <typename WorldType, typename... QueryCs>
  template <typename Arch, typename Fn>
  void View<WorldType, QueryCs...>::iterate_archetype(Arch &arch, Fn &&fn) {
    if constexpr (gen::HasAllComponents<typename Arch::Components, QueryCs...>) {
      const usize n = arch.count;
      if (n == 0) return;

      Entity* entities_ptr = arch.get_entities().data();
      eastl::tuple<ComponentStorage<QueryCs>*...> cols = eastl::make_tuple(&arch.template get_row<QueryCs>()...);

      for (usize i = 0; i < n; ++i) {
        eastl::apply([&](ComponentStorage<QueryCs>*... arrays) {
          fn(entities_ptr[i], arrays->get(i)...);
        }, cols);
      }
    }
  }
  template <typename TList>
  struct ListToArchetype;

  template <typename... Cs>
  struct ListToArchetype<gen::List<Cs...>> {
    using type = Archetype<Cs...>;
  };

  template <typename ArchetypeList>
  struct WorldFromList;

  template <typename... Archetypes>
  struct WorldFromList<gen::List<Archetypes...>> {
    using type = World<typename ListToArchetype<Archetypes>::type...>;
  };
}
