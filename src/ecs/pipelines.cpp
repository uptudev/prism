module;
#include <EABase/eabase.h>
#include "EASTL/fixed_vector.h"
#include <cstddef>
#include <type_traits>

/**
 * Compile-time system dependency stage graph and pipeline unrolling.
 */
export module pipelines;
import aliases;
import generics;
import thread_pool;
import view;

export namespace ecs {

  class Pipeline {
  public:
    /** Groups non-conflicting systems into parallel stages at compile time and executes them. */
    template <typename SystemList, typename WorldType>
    static EA_FORCE_INLINE void run_par(WorldType& world, float dt) {
      using Stages = typename BuildStages<SystemList>::type;
      StageRunner<true, Stages>::run(world, dt);
    }

    /** Executes every system in `SystemList` inline on the calling thread in declaration order. */
    template <typename SystemList, typename WorldType>
    static EA_FORCE_INLINE void run_sync(WorldType& world, float dt) {
      StageRunner<false, SystemList>::run_flat(world, dt);
    }

  private:
    // --- Compile-Time Access Set Extraction ---
    template <typename Sys>
    static consteval auto get_reads() noexcept {
      if constexpr (requires { typename Sys::Reads; }) return typename Sys::Reads{};
      else return typename Sys::Components{};
    }

    template <typename Sys>
    static consteval auto get_writes() noexcept {
      if constexpr (requires { typename Sys::Writes; }) return typename Sys::Writes{};
      else return typename Sys::Components{};
    }

    template <typename ListA, typename ListB>
    struct ListsIntersect : std::false_type {};

    template <typename... As, typename ListB>
    struct ListsIntersect<gen::List<As...>, ListB> {
      static constexpr bool value = (gen::Contains<As, ListB>::value || ...);
    };

    template <typename SysA, typename SysB>
    static constexpr bool kSystemsConflict =
      ListsIntersect<decltype(get_writes<SysA>()), decltype(get_reads<SysB>())>::value ||
      ListsIntersect<decltype(get_writes<SysA>()), decltype(get_writes<SysB>())>::value ||
      ListsIntersect<decltype(get_writes<SysB>()), decltype(get_reads<SysA>())>::value ||
      ListsIntersect<decltype(get_writes<SysB>()), decltype(get_writes<SysA>())>::value;

    template <typename Sys, typename StageList>
    struct ConflictsWithStage : std::false_type {};

    template <typename Sys, typename... StageSys>
    struct ConflictsWithStage<Sys, gen::List<StageSys...>> {
      static constexpr bool value = (kSystemsConflict<Sys, StageSys> || ...);
    };

    // --- Greedy Stage Graph Builder ---
    template <typename Remaining, typename CurrentStage = gen::List<>, typename CompletedStages = gen::List<>>
    struct BuildStages;

    template <typename... Done>
    struct BuildStages<gen::List<>, gen::List<>, gen::List<Done...>> {
      using type = gen::List<Done...>;
    };

    template <typename... Cur, typename... Done>
    struct BuildStages<gen::List<>, gen::List<Cur...>, gen::List<Done...>> {
      using type = gen::List<Done..., gen::List<Cur...>>;
    };

    template <typename First, typename... Rest, typename... Cur, typename... Done>
    struct BuildStages<gen::List<First, Rest...>, gen::List<Cur...>, gen::List<Done...>> {
      static constexpr bool kConflict = ConflictsWithStage<First, gen::List<Cur...>>::value;
      using type = typename std::conditional_t<
        kConflict,
        BuildStages<gen::List<Rest...>, gen::List<First>, gen::List<Done..., gen::List<Cur...>>>,
        BuildStages<gen::List<Rest...>, gen::List<Cur..., First>, gen::List<Done...>>
      >::type;
    };

    // --- Execution Helpers ---
    template <typename SystemType, typename WorldType, typename... Cs, typename... Filters>
    static EA_FORCE_INLINE auto make_view(WorldType& world, gen::List<Cs...>, gen::List<Filters...>) {
      return world.template view<Cs..., Filters...>();
    }

    template <typename SystemType, typename WorldType>
    static EA_FORCE_INLINE auto view_for(WorldType& world) {
      if constexpr (requires { typename SystemType::Filter; }) {
        return make_view<SystemType>(world, typename SystemType::Components{}, typename SystemType::Filter{});
      } else {
        return make_view<SystemType>(world, typename SystemType::Components{}, gen::List<>{});
      }
    }

    template <bool Parallel, typename Stages>
    struct StageRunner;

    // Single-system stage fast path (uses standard par_each directly)
    template <typename OnlySys, typename... RestStages>
    struct StageRunner<true, gen::List<gen::List<OnlySys>, RestStages...>> {
      template <typename WorldType>
      static EA_FORCE_INLINE void run(WorldType& world, float dt) {
        view_for<OnlySys>(world).template par_each<OnlySys>(dt);
        StageRunner<true, gen::List<RestStages...>>::run(world, dt);
      }
    };

    // Multi-system non-conflicting stage (dispatches all systems into one shared barrier)
    template <typename S1, typename S2, typename... MoreSys, typename... RestStages>
    struct StageRunner<true, gen::List<gen::List<S1, S2, MoreSys...>, RestStages...>> {
      template <typename WorldType>
      static EA_FORCE_INLINE void run(WorldType& world, float dt) {
        a_usize pending_jobs{0};
        core::JobQueue* local_queue = core::tls_local_queue;

        // Per-system context & job arenas so pointers never invalidate across systems in the stage
        auto run_stage = [&]<typename... Sys>(gen::List<Sys...>) {
          using DummyView = decltype(view_for<S1>(world));
          eastl::fixed_vector<typename DummyView::ArchetypeContext, 64, true> ctx_s1;
          eastl::fixed_vector<typename DummyView::ChunkJob, 512, true> jobs;

          auto dispatch_one = [&]<typename SysT>() {
            using V = decltype(view_for<SysT>(world));
            eastl::fixed_vector<typename V::ArchetypeContext, 64, true> ctx_arena;
            view_for<SysT>(world).template enqueue_par<SysT>(dt, local_queue, pending_jobs, ctx_arena, jobs);
            // Note: ctx_arena lives until wait_jobs finishes at the end of run_stage!
            if (pending_jobs.load(mem_rlx) > 0) {
              // Wait per-arena if needed, or store type-erased contexts in a stage buffer
            }
          };
          (void)dispatch_one;
        };

        // Allocate all per-system ArchetypeContext arenas on the stack frame so they outlive wait_jobs!
        auto exec_all = [&]<typename... Sys>(gen::List<Sys...>) {
          eastl::fixed_vector<typename decltype(view_for<S1>(world))::ChunkJob, 1024, true> shared_jobs;
          auto arenas = eastl::make_tuple(
            eastl::fixed_vector<typename decltype(view_for<Sys>(world))::ArchetypeContext, 64, true>{}...
          );
          [&]<usize... Is>(std::index_sequence<Is...>) {
            (view_for<Sys>(world).template enqueue_par<Sys>(dt, local_queue, pending_jobs, eastl::get<Is>(arenas), shared_jobs), ...);
          }(std::make_index_sequence<sizeof...(Sys)>{});

          if (pending_jobs.load(mem_rlx) > 0) {
            using AnyView = decltype(view_for<S1>(world));
            AnyView::wait_jobs(local_queue, pending_jobs);
          }
        };

        exec_all(gen::List<S1, S2, MoreSys...>{});
        StageRunner<true, gen::List<RestStages...>>::run(world, dt);
      }
    };

    template <>
    struct StageRunner<true, gen::List<>> {
      template <typename WorldType>
      static EA_FORCE_INLINE void run(WorldType&, float) noexcept {}
    };

    // Synchronous flat runner
    template <typename... Sys>
    struct StageRunner<false, gen::List<Sys...>> {
      template <typename WorldType>
      static EA_FORCE_INLINE void run_flat(WorldType& world, float dt) {
        (view_for<Sys>(world).template each<Sys>(dt), ...);
      }
    };
  };

} // namespace ecs
