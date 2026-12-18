module;
#include "EABase/eabase.h"
#include "EASTL/fixed_vector.h"
#include "EASTL/tuple.h"
#include "../core/macros.hpp"

#include <algorithm>
#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>

/**
 * Non-owning archetype query views for synchronous and parallel system execution.
 */
export module view;
import aliases;
import archetypes;
import clock;
import commands;
import entities;
import generics;
import thread_pool;

export namespace ecs {

  /** Unified system invocation probing optional `Commands` and `Entity` leading arguments. */
  template <typename SystemType, typename... Cs>
  EA_FORCE_INLINE void invoke_system(Commands cmd, Entity entity, float dt, Cs&&... components) {
    if constexpr (requires { SystemType::update(cmd, entity, std::forward<Cs>(components)..., dt); }) {
      SystemType::update(cmd, entity, std::forward<Cs>(components)..., dt);
    } else if constexpr (requires { SystemType::update(cmd, std::forward<Cs>(components)..., dt); }) {
      SystemType::update(cmd, std::forward<Cs>(components)..., dt);
    } else if constexpr (requires { SystemType::update(entity, std::forward<Cs>(components)..., dt); }) {
      SystemType::update(entity, std::forward<Cs>(components)..., dt);
    } else {
      SystemType::update(std::forward<Cs>(components)..., dt);
    }
  }

  /**
   * Non-owning query view matching all archetypes containing `QueryCs...`.
   */
  template <typename WorldType, typename... QueryCs>
  class View {
  public:
    explicit View(WorldType& w) noexcept : world_(w) {}

    /** Iterates matching entities synchronously using a callable `fn(entity, components...)`. */
    template <typename Fn>
    void each(Fn&& fn);

    /** Iterates matching entities synchronously using a stateless `SystemType::update(...)`. */
    template <typename SystemType>
    void each(float dt);

    /**
     * Splits matching archetypes into ~128 contiguous chunks, pushes them onto the
     * active worker's `JobQueue`, and helps drain jobs until all chunks finish.
     */
    template <typename SystemType>
    void par_each(float dt);

  private:
    struct ArchetypeContext {
      Entity* entities;
      WorldType* world;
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

    WorldType& world_;
  };

  // --- View Implementation ---

  template <typename WorldType, typename... QueryCs>
  template <typename Fn>
  void View<WorldType, QueryCs...>::each(Fn&& fn) {
    eastl::apply([&](auto&... archs) {
      (iterate_archetype(archs, std::forward<Fn>(fn)), ...);
    }, world_.archetypes_);
  }

  template <typename WorldType, typename... QueryCs>
  template <typename SystemType>
  void View<WorldType, QueryCs...>::each(float dt) {
    Commands cmd = world_.commands();
    each([cmd, dt](Entity entity, auto&&... components) LAMBDA_FORCE_INLINE {
      invoke_system<SystemType>(cmd, entity, dt, std::forward<decltype(components)>(components)...);
    });
  }

  template <typename WorldType, typename... QueryCs>
  template <typename Arch, typename Fn>
  void View<WorldType, QueryCs...>::iterate_archetype(Arch& arch, Fn&& fn) {
    if constexpr (gen::HasAllComponents<typename Arch::Components, QueryCs...>) {
      const uint32_t n = static_cast<uint32_t>(arch.count);
      if (n == 0) [[unlikely]] return;

      Entity* __restrict entities = arch.get_entities().data();

      auto unpack_all = [&](auto&& self, auto&& bound_getters, auto* first_col, auto*... rest_cols) LAMBDA_FORCE_INLINE {
        first_col->with_ptrs(first_col->span(), [&](auto* __restrict... ptrs) LAMBDA_FORCE_INLINE {
          auto getter = [=](uint32_t idx) LAMBDA_FORCE_INLINE -> decltype(auto) {
            return std::remove_pointer_t<decltype(first_col)>::make_ref(idx, ptrs...);
          };
          auto next_getters = eastl::tuple_cat(bound_getters, eastl::make_tuple(getter));
          if constexpr (sizeof...(rest_cols) > 0) {
            self(self, next_getters, rest_cols...);
          } else {
            eastl::apply([&](auto... component_getters) LAMBDA_FORCE_INLINE {
              LOOP_IVDEP
              for (uint32_t i = 0; i < n; ++i) {
                fn(entities[i], component_getters(i)...);
              }
            }, next_getters);
          }
        });
      };

      unpack_all(unpack_all, eastl::tuple<>{}, &arch.template get_row<QueryCs>()...);
    }
  }

  template <typename WorldType, typename... QueryCs>
  template <typename SystemType>
  void View<WorldType, QueryCs...>::par_each(float dt) {
    constexpr usize kMaxTotalChunks = 512;
    constexpr usize kMinChunkSize = 64;
    constexpr usize kTotalArchetypes = std::tuple_size_v<decltype(world_.archetypes_)>;

    usize total_matching_entities = 0;
    usize matching_archetypes = 0;
    eastl::apply([&](auto&... archs) {
      auto count_arch = [&](auto& arch) {
        if constexpr (gen::HasAllComponents<typename std::decay_t<decltype(arch)>::Components, QueryCs...>) {
          if (arch.count > 0) {
            total_matching_entities += arch.count;
            ++matching_archetypes;
          }
        }
      };
      (count_arch(archs), ...);
    }, world_.archetypes_);

    if (total_matching_entities == 0) return;

    const usize workers = std::max<usize>(1, world_.worker_count());
    const usize target_chunks = std::clamp<usize>(workers * 2, matching_archetypes, kMaxTotalChunks);
    const usize max_chunks_for_entities = std::max<usize>(1, kMaxTotalChunks - matching_archetypes);

    const usize by_workers = (total_matching_entities + target_chunks - 1) / target_chunks;
    const usize by_cap = (total_matching_entities + max_chunks_for_entities - 1) / max_chunks_for_entities;
    const usize raw_chunk = std::max({ kMinChunkSize, by_workers, by_cap });
    const usize chunk_size = align_up(raw_chunk, 16);

    a_usize pending_jobs{0};
    core::JobQueue* local_queue = core::tls_local_queue;

    eastl::fixed_vector<ArchetypeContext, 64, true> contexts;
    contexts.reserve(kTotalArchetypes);
    eastl::fixed_vector<ChunkJob, kMaxTotalChunks, true> jobs;

    auto build_chunks = [&](auto& arch) {
      if constexpr (gen::HasAllComponents<typename std::decay_t<decltype(arch)>::Components, QueryCs...>) {
        const usize total_entities = arch.count;
        if (total_entities == 0) return;

        contexts.push_back(ArchetypeContext{
          arch.get_entities().data(),
          &world_,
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
      if (!core::try_push_local_job(local_queue, job)) [[unlikely]] {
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
    const float local_dt = ctx->dt;
    const uint32_t count = static_cast<uint32_t>(payload->end - payload->start);
    const usize start = payload->start;
    Entity* __restrict entities = ctx->entities + start;
    Commands cmd = ctx->world->commands();

    auto unpack_all = [&](auto&& self, auto&& bound_getters, auto* first_col, auto*... rest_cols) LAMBDA_FORCE_INLINE {
      first_col->with_ptrs(first_col->span(), [&](auto* __restrict... ptrs) LAMBDA_FORCE_INLINE {
        auto getter = [=, ...ptrs = (ptrs + start)](uint32_t idx) LAMBDA_FORCE_INLINE -> decltype(auto) {
          return std::remove_pointer_t<decltype(first_col)>::make_ref(idx, ptrs...);
        };
        auto next_getters = eastl::tuple_cat(bound_getters, eastl::make_tuple(getter));
        if constexpr (sizeof...(rest_cols) > 0) {
          self(self, next_getters, rest_cols...);
        } else {
          eastl::apply([&](auto... component_getters) LAMBDA_FORCE_INLINE {
            if constexpr (requires { requires SystemType::kNoVectorize; }) {
              for (uint32_t i = 0; i < count; ++i) {
                invoke_system<SystemType>(cmd, entities[i], local_dt, component_getters(i)...);
              }
            }
            else {
              LOOP_IVDEP
              for (uint32_t i = 0; i < count; ++i) {
                invoke_system<SystemType>(cmd, entities[i], local_dt, component_getters(i)...);
              }
            }
          }, next_getters);
        }
      });
    };

    eastl::apply([&](ComponentStorage<QueryCs>*... raw_cols) LAMBDA_FORCE_INLINE {
      unpack_all(unpack_all, eastl::tuple<>{}, raw_cols...);
    }, ctx->component_arrays);

    ctx->pending_counter->fetch_sub(1, mem_rel);
  }

} // namespace ecs
