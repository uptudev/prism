module;
#include "EASTL/tuple.h"
#include "EASTL/vector.h"
#include <thread>
#include <type_traits>
#include <utility>

export module world;
import thread_pool;
import aliases;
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
        using ArchSig = typename std::decay_t<decltype(arch)>::Signature;
        using TargetSig = typename EntityType::Signature;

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
    static constexpr usize kChunkSize = 128;
    template <typename Fn>
    struct ChunkPayload {
      Entity *entities;
      eastl::tuple<QueryCs*...> component_arrays;
      Fn fn;
      usize start;
      usize end;
      a_usize& pending_counter;
      ChunkPayload(Entity* ent, eastl::tuple<QueryCs*...> arrays, Fn f, usize s, usize e, a_usize& counter)
        : entities(ent), component_arrays(arrays), fn(f), start(s), end(e), pending_counter(counter) {}

    };

    template <typename Fn>
    static void execute_chunk_job(void *raw_payload);
    template <typename Arch, typename Fn>
    void iterate_archetype(Arch &arch, Fn &&fn);
    template <typename Arch, typename Fn>
    void parallel_iterate_archetype(Arch &arch, Fn &&fn, core::JobQueue* local_queue, a_usize& pending_jobs);

  public:
    explicit View(WorldType& w) : world_(w) {}
    template <typename Fn> void each(Fn &&fn);
    template <typename Fn> void par_each(Fn &&fn);
  };

  template <typename WorldType, typename... QueryCs>
  template <typename Fn>
  void View<WorldType, QueryCs...>::par_each(Fn &&fn) {
    a_usize pending_jobs{0};
    core::JobQueue* local_queue = core::tls_local_queue;
    eastl::apply([&](auto&... archs) {
      (parallel_iterate_archetype(archs, fn, local_queue, pending_jobs), ...);
    }, world_.archetypes_);
    while (pending_jobs.load(mem_acq) > 0) {
      if (auto job = core::try_pop_local_job(local_queue)) {
        job->execute();
        continue;
      }
      std::this_thread::yield();
    }
  }

  template <typename WorldType, typename... QueryCs>
  template <typename Fn>
  void View<WorldType, QueryCs...>::each(Fn &&fn) {
    eastl::apply(
        [&](auto &...archs) {
          (iterate_archetype(archs, std::forward<Fn>(fn)), ...);
        }, world_.archetypes_);
  }

  template <typename WorldType, typename... QueryCs>
  template <typename Arch, typename Fn>
  void View<WorldType, QueryCs...>::iterate_archetype(Arch &arch, Fn &&fn) {
    if constexpr (gen::HasAllComponents<typename Arch::Signature, QueryCs...>) {
      const usize n = arch.count;
      if (n == 0) return;

      Entity* entities_ptr = arch.get_entities().data();
      eastl::tuple<QueryCs*...> rows = eastl::make_tuple(arch.template get_row<QueryCs>().data()...);

      for (usize i = 0; i < n; ++i) {
        eastl::apply([&](QueryCs*... arrays) {
          fn(entities_ptr[i], arrays[i]...);
        }, rows);
      }
    }
  }

  template <typename WorldType, typename... QueryCs>
  template <typename Arch, typename Fn>
  void View<WorldType, QueryCs...>::parallel_iterate_archetype(Arch &arch, Fn &&fn, core::JobQueue* local_queue, a_usize& pending_jobs) {
    if constexpr (gen::HasAllComponents<typename Arch::Signature, QueryCs...>) {
      const usize total_entities = arch.count;
      if (total_entities == 0) return;

      Entity* entities_ptr = arch.get_entities().data();
      eastl::tuple<QueryCs*...> arrays = eastl::make_tuple(arch.template get_row<QueryCs>().data()...);

      using DecayedFn = std::decay_t<Fn>;
      for (usize start = 0; start < total_entities; start += kChunkSize) {
        usize end = std::min(start + kChunkSize, total_entities);
        auto *payload = static_cast<ChunkPayload<DecayedFn> *>(
          ::operator new(sizeof(ChunkPayload<DecayedFn>)));
        new (payload) ChunkPayload<DecayedFn>{entities_ptr, arrays, fn, start, end, pending_jobs};
        pending_jobs.fetch_add(1, mem_rlx);
        core::Job job(execute_chunk_job<DecayedFn>, payload);
        if (!core::try_push_local_job(local_queue, job)) {
          // if queue is saturated, execute on current thread
          execute_chunk_job<DecayedFn>(payload);
        }
      }
    }
  }

  template <typename WorldType, typename... QueryCs>
  template <typename Fn>
  void View<WorldType, QueryCs...>::execute_chunk_job(void *raw_payload) {
    auto *payload = static_cast<ChunkPayload<Fn> *>(raw_payload);
    auto &fn = payload->fn;
    a_usize& counter = payload->pending_counter;

    for (usize i = payload->start; i < payload->end; ++i) {
      eastl::apply([&](QueryCs*... arrays) {
        fn(payload->entities[i], arrays[i]...);
      }, payload->component_arrays);
    }

    counter.fetch_sub(1, mem_rel);
    payload->~ChunkPayload<Fn>();
    ::operator delete(payload);
  }

  template <typename TList>
  struct TypeListToArchetype;

  template <typename... Cs>
  struct TypeListToArchetype<gen::TypeList<Cs...>> {
    using type = Archetype<Cs...>;
  };

  template <typename ArchetypeList>
  struct WorldFromList;

  template <typename... Archetypes>
  struct WorldFromList<gen::TypeList<Archetypes...>> {
    using type = World<typename TypeListToArchetype<Archetypes>::type...>;
  };
}
