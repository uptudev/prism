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
import events;
import generics;
import thread_pool;

export namespace ecs {

  template <typename... Cs>
  struct With {};

  template <typename... Cs>
  struct Without {};

  namespace filter {
    template <typename T> struct IsWith : std::false_type {};
    template <typename... Cs> struct IsWith<With<Cs...>> : std::true_type {};

    template <typename T> struct IsWithout : std::false_type {};
    template <typename... Cs> struct IsWithout<Without<Cs...>> : std::true_type {};

    template <typename T>
    struct FilterList { using type = gen::List<T>; };
    template <typename... Cs>
    struct FilterList<With<Cs...>> { using type = gen::List<Cs...>; };
    template <typename... Cs>
    struct FilterList<Without<Cs...>> { using type = gen::List<Cs...>; };

    template <typename... Lists> struct ConcatLists;
    template <> struct ConcatLists<> { using type = gen::List<>; };
    template <typename... As> struct ConcatLists<gen::List<As...>> { using type = gen::List<As...>; };
    template <typename... As, typename... Bs, typename... Rest>
    struct ConcatLists<gen::List<As...>, gen::List<Bs...>, Rest...> {
      using type = typename ConcatLists<gen::List<As..., Bs...>, Rest...>::type;
    };

    template <typename ArchComps, typename ReqList, typename ExclList>
    struct MatchesQuery : std::false_type {};

    template <typename ArchComps, typename... Reqs, typename... Excls>
    struct MatchesQuery<ArchComps, gen::List<Reqs...>, gen::List<Excls...>> {
      static constexpr bool value =
        gen::HasAllComponents<ArchComps, Reqs...> &&
        !(gen::Contains<Excls, ArchComps>::value || ...);
    };
  } // namespace filter

  /** Read-only singleton resource handle injected into systems from `World`. */
  template <typename T>
  struct Res {
    const T* ptr;
    constexpr const T& get() const noexcept { return *ptr; }
    constexpr const T& operator*() const noexcept { return *ptr; }
    constexpr const T* operator->() const noexcept { return ptr; }
  };

  /** Mutable singleton resource handle injected into systems from `World`. */
  template <typename T>
  struct ResMut {
    T* ptr;
    constexpr T& get() const noexcept { return *ptr; }
    constexpr T& operator*() const noexcept { return *ptr; }
    constexpr T* operator->() const noexcept { return ptr; }
  };

  template <typename T> struct IsResourceParam : std::false_type {};
  template <typename T> struct IsResourceParam<Res<T>> : std::true_type {};
  template <typename T> struct IsResourceParam<ResMut<T>> : std::true_type {};
  template <typename T>
  inline constexpr bool is_resource_param_v = IsResourceParam<std::remove_cvref_t<T>>::value;

  namespace detail {
    template <typename... Lists> struct ConcatResLists;
    template <> struct ConcatResLists<> { using type = gen::List<>; };
    template <typename... As> struct ConcatResLists<gen::List<As...>> { using type = gen::List<As...>; };
    template <typename... As, typename... Bs, typename... Rest>
    struct ConcatResLists<gen::List<As...>, gen::List<Bs...>, Rest...> {
      using type = typename ConcatResLists<gen::List<As..., Bs...>, Rest...>::type;
    };
  } // namespace detail

  template <typename Param, typename WorldType>
  EA_FORCE_INLINE auto fetch_resource(WorldType& world) {
    using Raw = std::remove_cvref_t<Param>;
    return [&]<template <typename> class Wrapper, typename T>(Wrapper<T>*) {
      return Wrapper<T>{&world.template resource<T>()};
    }(static_cast<Raw*>(nullptr));
  }

  template <typename FnPtr>
  struct ExtractResourceParams { using type = gen::List<>; };

  template <typename R, typename... Args>
  struct ExtractResourceParams<R (*)(Args...)> {
    using type = typename detail::ConcatResLists<
      std::conditional_t<is_resource_param_v<Args>, gen::List<std::remove_cvref_t<Args>>, gen::List<>>...
    >::type;
  };

  template <typename SystemType, typename WorldType>
  EA_FORCE_INLINE auto bind_system_resources(WorldType& world) {
    using ResList = typename ExtractResourceParams<decltype(&SystemType::update)>::type;
    using ReadEventList = decltype([] {
      if constexpr (requires { typename SystemType::ReadsEvents; }) return typename SystemType::ReadsEvents{};
      else return gen::List<>{};
    }());
    using WriteEventList = decltype([] {
      if constexpr (requires { typename SystemType::WritesEvents; }) return typename SystemType::WritesEvents{};
      else return gen::List<>{};
    }());

    auto res_tuple = [&]<typename... ResParams>(gen::List<ResParams...>) LAMBDA_FORCE_INLINE {
      return eastl::make_tuple(fetch_resource<ResParams>(world)...);
    }(ResList{});

    auto read_event_tuple = [&]<typename... Events>(gen::List<Events...>) LAMBDA_FORCE_INLINE {
      return eastl::make_tuple(EventReader<Events>{world.template event_queue<Events>().read_span()}...);
    }(ReadEventList{});

    auto write_event_tuple = [&]<typename... Events>(gen::List<Events...>) LAMBDA_FORCE_INLINE {
      return eastl::make_tuple(EventWriter<Events>{&world.template event_queue<Events>().local_buffer()}...);
    }(WriteEventList{});

    return eastl::tuple_cat(res_tuple, read_event_tuple, write_event_tuple);
  }

  /** Unified system invocation accepting pre-bound resource tuple `res_tuple` hoisted outside the entity loop. */
  template <typename SystemType, typename ResTuple, typename... Cs>
  EA_FORCE_INLINE void invoke_system_with_res(Commands cmd, Entity entity, float dt, const ResTuple& res_tuple, Cs&&... components) {
    eastl::apply([&](const auto&... res_args) LAMBDA_FORCE_INLINE {
      if constexpr (requires { SystemType::update(cmd, entity, std::forward<Cs>(components)..., res_args..., dt); }) {
        SystemType::update(cmd, entity, std::forward<Cs>(components)..., res_args..., dt);
      } else if constexpr (requires { SystemType::update(cmd, std::forward<Cs>(components)..., res_args..., dt); }) {
        SystemType::update(cmd, std::forward<Cs>(components)..., res_args..., dt);
      } else if constexpr (requires { SystemType::update(entity, std::forward<Cs>(components)..., res_args..., dt); }) {
        SystemType::update(entity, std::forward<Cs>(components)..., res_args..., dt);
      } else {
        SystemType::update(std::forward<Cs>(components)..., res_args..., dt);
      }
    }, res_tuple);
  }

  struct ViewChunkJob {
    const void* ctx;
    usize start;
    usize end;
  };

  /**
   * Non-owning query view matching archetypes by component presence (`Cs...`, `With<...>`)
   * and exclusion (`Without<...>`).
   */
  template <typename WorldType, typename... QueryParams>
  class View {
    using DataList = typename filter::ConcatLists<
      std::conditional_t<!filter::IsWith<QueryParams>::value && !filter::IsWithout<QueryParams>::value, gen::List<QueryParams>, gen::List<>>...
    >::type;

    using WithList = typename filter::ConcatLists<
      std::conditional_t<filter::IsWith<QueryParams>::value, typename filter::FilterList<QueryParams>::type, gen::List<>>...
    >::type;

    using WithoutList = typename filter::ConcatLists<
      std::conditional_t<filter::IsWithout<QueryParams>::value, typename filter::FilterList<QueryParams>::type, gen::List<>>...
    >::type;

    using RequiredList = typename filter::ConcatLists<DataList, WithList>::type;

  private:
    template <typename Arch>
    static constexpr bool kMatchesArch = filter::MatchesQuery<typename Arch::Components, RequiredList, WithoutList>::value;

    template <typename... Cs>
    static auto make_storage_tuple(auto& arch, gen::List<Cs...>) {
      return eastl::make_tuple(&arch.template get_row<Cs>()...);
    }

    template <typename List> struct DataListToStorageTuple;
    template <typename... Cs> struct DataListToStorageTuple<gen::List<Cs...>> {
      using type = eastl::tuple<ComponentStorage<Cs>*...>;
    };

    template <typename SystemType>
    static void execute_chunk_job(void* raw_payload);

    template <typename Arch, typename Fn>
    void iterate_archetype(Arch& arch, Fn&& fn);

    WorldType& world_;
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

    /** Enqueues this view's chunks onto `local_queue` without waiting, incrementing `pending_jobs`. */
    template <typename SystemType, typename CtxArena, typename JobArena>
    void enqueue_par(float dt, core::JobQueue* local_queue, a_usize& pending_jobs, CtxArena& ctx_arena, JobArena& job_arena);

    /** Drains `local_queue` until `pending_jobs` hits zero. */
    static void wait_jobs(core::JobQueue* local_queue, a_usize& pending_jobs) {
      core::notify_workers();
      while (pending_jobs.load(mem_acq) > 0) {
        if (auto job = core::try_pop_local_job(local_queue)) {
          job->execute();
          continue;
        }
        core::cpu_pause();
      }
    }

    struct ArchetypeContext {
      Entity* entities;
      WorldType* world;
      typename DataListToStorageTuple<DataList>::type component_arrays;
      float dt;
      a_usize* pending_counter;
    };

  };

  // --- View Implementation ---

  template <typename WorldType, typename... QueryParams>
  template <typename Fn>
  void View<WorldType, QueryParams...>::each(Fn&& fn) {
    eastl::apply([&](auto&... archs) {
      (iterate_archetype(archs, std::forward<Fn>(fn)), ...);
    }, world_.archetypes_);
  }

  template <typename WorldType, typename... QueryParams>
  template <typename SystemType>
  void View<WorldType, QueryParams...>::each(float dt) {
    Commands cmd = world_.commands();
    const auto res_tuple = bind_system_resources<SystemType>(world_);
    each([cmd, dt, &res_tuple](Entity entity, auto&&... components) LAMBDA_FORCE_INLINE {
      invoke_system_with_res<SystemType>(cmd, entity, dt, res_tuple, std::forward<decltype(components)>(components)...);
    });
  }

  template <typename WorldType, typename... QueryParams>
  template <typename Arch, typename Fn>
  void View<WorldType, QueryParams...>::iterate_archetype(Arch& arch, Fn&& fn) {
    if constexpr (kMatchesArch<Arch>) {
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

      [&]<typename... Cs>(gen::List<Cs...>) LAMBDA_FORCE_INLINE {
        unpack_all(unpack_all, eastl::tuple<>{}, &arch.template get_row<Cs>()...);
      }(DataList{});
    }
  }

  template <typename WorldType, typename... QueryParams>
  template <typename SystemType>
  void View<WorldType, QueryParams...>::par_each(float dt) {
    a_usize pending_jobs{0};
    core::JobQueue* local_queue = core::tls_local_queue;
    eastl::fixed_vector<ArchetypeContext, 64, true> contexts;
    eastl::fixed_vector<ViewChunkJob, 512, true> jobs;
    enqueue_par<SystemType>(dt, local_queue, pending_jobs, contexts, jobs);
    if (pending_jobs.load(mem_rlx) > 0) wait_jobs(local_queue, pending_jobs);
  }

  template <typename WorldType, typename... QueryParams>
  template <typename SystemType, typename CtxArena, typename JobArena>
  void View<WorldType, QueryParams...>::enqueue_par(
    float dt, core::JobQueue* local_queue, a_usize& pending_jobs, CtxArena& contexts, JobArena& jobs
  ) {
    constexpr usize kMaxTotalChunks = 512;
    constexpr usize kMinChunkSize = 64;

    usize total_matching_entities = 0;
    usize matching_archetypes = 0;
    eastl::apply([&](auto&... archs) {
      auto count_arch = [&](auto& arch) {
        if constexpr (kMatchesArch<std::decay_t<decltype(arch)>>) {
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

    const usize job_begin = jobs.size();

    auto build_chunks = [&](auto& arch) {
      if constexpr (kMatchesArch<std::decay_t<decltype(arch)>>) {
        const usize total_entities = arch.count;
        if (total_entities == 0) return;

        contexts.push_back(ArchetypeContext{
          arch.get_entities().data(),
          &world_,
          make_storage_tuple(arch, DataList{}),
          dt,
          &pending_jobs
        });
        const auto* ctx_ptr = &contexts.back();

        for (usize start = 0; start < total_entities; start += chunk_size) {
          usize end = std::min(start + chunk_size, total_entities);
          jobs.push_back(ViewChunkJob{ctx_ptr, start, end});
        }
      }
    };

    eastl::apply([&](auto&... archs) {
      (build_chunks(archs), ...);
    }, world_.archetypes_);

    const usize added = jobs.size() - job_begin;
    if (added == 0) return;

    pending_jobs.fetch_add(added, mem_rlx);

    for (usize ji = job_begin; ji < jobs.size(); ++ji) {
      core::Job job(execute_chunk_job<SystemType>, &jobs[ji]);
      if (!core::try_push_local_job(local_queue, job)) [[unlikely]] {
        execute_chunk_job<SystemType>(&jobs[ji]);
      }
    }
  }

  template <typename WorldType, typename... QueryParams>
  template <typename SystemType>
  void View<WorldType, QueryParams...>::execute_chunk_job(void* raw_payload) {
    auto* payload = static_cast<ViewChunkJob*>(raw_payload);
    const auto* ctx = static_cast<const ArchetypeContext*>(payload->ctx);
    const float local_dt = ctx->dt;
    const uint32_t count = static_cast<uint32_t>(payload->end - payload->start);
    const usize start = payload->start;
    Entity* __restrict entities = ctx->entities + start;
    Commands cmd = ctx->world->commands();
    const auto res_tuple = bind_system_resources<SystemType>(*ctx->world);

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
                invoke_system_with_res<SystemType>(cmd, entities[i], local_dt, res_tuple, component_getters(i)...);
              }
            }
            else {
              LOOP_IVDEP
              for (uint32_t i = 0; i < count; ++i) {
                invoke_system_with_res<SystemType>(cmd, entities[i], local_dt, res_tuple, component_getters(i)...);
              }
            }
          }, next_getters);
        }
      });
    };

    eastl::apply([&](auto*... raw_cols) LAMBDA_FORCE_INLINE {
      unpack_all(unpack_all, eastl::tuple<>{}, raw_cols...);
    }, ctx->component_arrays);

    ctx->pending_counter->fetch_sub(1, mem_rel);
  }

} // namespace ecs
