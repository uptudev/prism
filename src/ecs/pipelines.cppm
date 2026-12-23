module;
#include <cstddef>

#include <EABase/eabase.h>
#include <EASTL/fixed_vector.h>
#include <EASTL/string_view.h>
#include <EASTL/tuple.h>
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>
#include <tracy/Tracy.hpp>

#include "../core/macros.hpp"

/**
 * Compile-time system dependency stage graph and pipeline unrolling.
 */
export module pipelines;
import aliases;
import entities;
import generics;
import thread_pool;
import view;

export namespace ecs {

  /// Concept satisfied by ECS systems declaring `Components` and `update`.
  template <typename Sys>
  concept System = requires {
    typename Sys::Components;
    &Sys::update;
  };

  /// Concept satisfied by systems with an empty `Components` list.
  template <typename Sys>
  concept StatelessSystem =
    System<Sys> && eastl::is_same_v<typename Sys::Components, gen::List<>>;

  /// Compile-time dependency scheduler and stage executor for ECS systems.
  class Pipeline {
  public:
    /**
     * Groups non-conflicting systems into parallel stages at compile time and
     * executes them.
     */
    template <typename SystemList, typename WorldType>
    static EA_FORCE_INLINE void run_par(WorldType& world, float dt) {
      using Stages = typename BuildStages<SystemList>::type;
      StageRunner<true, Stages>::run(world, dt);
    }

    /**
     * Executes every system in `SystemList` inline on the calling thread in
     * declaration order.
     */
    template <typename SystemList, typename WorldType>
    static EA_FORCE_INLINE void run_sync(WorldType& world, float dt) {
      StageRunner<false, SystemList>::run_flat(world, dt);
    }

  private:
    // Compile-time access set extraction
    template <typename T>
    struct ResReadTag {};

    template <typename T>
    struct ResWriteTag {};

    template <typename T>
    struct EventTag {};

    template <typename FnPtr>
    struct ExtractResAccess {
      using Reads = gen::List<>;
      using Writes = gen::List<>;
    };

    template <typename R, typename... Args>
    struct ExtractResAccess<R (*)(Args...)> {
      template <typename P>
      static consteval auto map_read() {
        using Raw = eastl::remove_cvref_t<P>;
        if constexpr (
          requires { typename Raw::ptr; } &&
          is_resource_param_v<Raw>
        ) {
          return [&]<template <typename> class W, typename T>(W<T>*) {
            if constexpr (eastl::is_same_v<W<T>, Res<T>>) {
              return gen::List<ResReadTag<T>>{};
            } else {
              return gen::List<>{};
            }
          }(static_cast<Raw*>(nullptr));
        } else {
          return gen::List<>{};
        }
      }

      template <typename P>
      static consteval auto map_write() {
        using Raw = eastl::remove_cvref_t<P>;
        if constexpr (
          requires { typename Raw::ptr; } &&
          is_resource_param_v<Raw>
        ) {
          return [&]<template <typename> class W, typename T>(W<T>*) {
            if constexpr (eastl::is_same_v<W<T>, ResMut<T>>) {
              return gen::List<ResWriteTag<T>>{};
            } else {
              return gen::List<>{};
            }
          }(static_cast<Raw*>(nullptr));
        } else {
          return gen::List<>{};
        }
      }

      using Reads =
        typename filter::ConcatLists<decltype(map_read<Args>())...>::type;
      using Writes =
        typename filter::ConcatLists<decltype(map_write<Args>())...>::type;
    };

    template <typename EventList>
    struct MapEventTags;

    template <typename... Events>
    struct MapEventTags<gen::List<Events...>> {
      using type = gen::List<EventTag<Events>...>;
    };

    template <System Sys>
    static consteval auto get_reads() noexcept {
      using CompReads = decltype([] {
        if constexpr (requires { typename Sys::Reads; }) {
          return typename Sys::Reads{};
        } else {
          return typename Sys::Components{};
        }
      }());
      using ResReads = typename ExtractResAccess<decltype(&Sys::update)>::Reads;
      using RawEventReads = decltype([] {
        if constexpr (requires { typename Sys::ReadsEvents; }) {
          return typename Sys::ReadsEvents{};
        } else {
          return typename gen::List<>{};
        }
      }());
      using EventReads = typename MapEventTags<RawEventReads>::type;
      return typename filter::ConcatLists<
        CompReads, ResReads, EventReads
      >::type{};
    }

    template <System Sys>
    static consteval auto get_writes() noexcept {
      using CompWrites = decltype([] {
        if constexpr (requires { typename Sys::Writes; }) {
          return typename Sys::Writes{};
        } else {
          return typename Sys::Components{};
        }
      }());
      using ResWrites =
        typename ExtractResAccess<decltype(&Sys::update)>::Writes;
      using RawEventWrites = decltype([] {
        if constexpr (requires { typename Sys::WritesEvents; }) {
          return typename Sys::WritesEvents{};
        } else {
          return typename gen::List<>{};
        }
      }());
      using EventWrites = typename MapEventTags<RawEventWrites>::type;
      return typename filter::ConcatLists<
        CompWrites, ResWrites, EventWrites
      >::type{};
    }

    template <typename ListA, typename ListB>
    struct ListsIntersect : eastl::false_type {};

    template <typename... As, typename ListB>
    struct ListsIntersect<gen::List<As...>, ListB> {
      static constexpr bool value = (gen::InList<As, ListB> || ...);
    };

    template <System SysA, System SysB>
    static constexpr bool SYSTEMS_CONFLICT =
      ListsIntersect<
        decltype(get_writes<SysA>()), decltype(get_reads<SysB>())
      >::value ||
      ListsIntersect<
        decltype(get_writes<SysA>()), decltype(get_writes<SysB>())
      >::value ||
      ListsIntersect<
        decltype(get_writes<SysB>()), decltype(get_reads<SysA>())
      >::value ||
      ListsIntersect<
        decltype(get_writes<SysB>()), decltype(get_writes<SysA>())
      >::value;

    template <System Sys, typename StageList>
    struct ConflictsWithStage : eastl::false_type {};

    template <System Sys, System... StageSys>
    struct ConflictsWithStage<Sys, gen::List<StageSys...>> {
      static constexpr bool value = (SYSTEMS_CONFLICT<Sys, StageSys> || ...);
    };
    // Greedy stage graph builder
    template <
      typename Remaining,
      typename CurrentStage = gen::List<>,
      typename CompletedStages = gen::List<>
    >
    struct BuildStages;

    template <typename... Done>
    struct BuildStages<gen::List<>, gen::List<>, gen::List<Done...>> {
      using type = gen::List<Done...>;
    };

    template <typename... Cur, typename... Done>
    struct BuildStages<gen::List<>, gen::List<Cur...>, gen::List<Done...>> {
      using type = gen::List<Done..., gen::List<Cur...>>;
    };

    template <
      System First,
      System... Rest,
      System... Cur,
      typename... Done
    >
    struct BuildStages<
      gen::List<First, Rest...>,
      gen::List<Cur...>,
      gen::List<Done...>
    > {
      static constexpr bool CONFLICT =
        ConflictsWithStage<First, gen::List<Cur...>>::value;
      using type = typename eastl::conditional_t<
        CONFLICT,
        BuildStages<
          gen::List<Rest...>,
          gen::List<First>,
          gen::List<Done..., gen::List<Cur...>>
        >,
        BuildStages<
          gen::List<Rest...>,
          gen::List<Cur..., First>,
          gen::List<Done...>
        >
      >::type;
    };

    // Execution helpers
    template <
      System SystemType,
      typename WorldType,
      typename... Cs,
      typename... Filters
    >
    static EA_FORCE_INLINE auto make_view(
      WorldType& world,
      gen::List<Cs...>,
      gen::List<Filters...>
    ) {
      return world.template view<Cs..., Filters...>();
    }

    template <System SystemType, typename WorldType>
    static EA_FORCE_INLINE auto view_for(WorldType& world) {
      if constexpr (requires { typename SystemType::Filter; }) {
        return make_view<SystemType>(
          world,
          typename SystemType::Components{},
          typename SystemType::Filter{}
        );
      } else {
        return make_view<SystemType>(
          world,
          typename SystemType::Components{},
          gen::List<>{}
        );
      }
    }

    template <bool Parallel, typename Stages>
    struct StageRunner;

    template <System Sys, typename WorldType>
    static EA_FORCE_INLINE void run_one_par(WorldType& world, float dt) {
      ZoneScoped;
      constexpr eastl::string_view sys_name = gen::type_name<Sys>();
      ZoneName(sys_name.data(), sys_name.size());
      if constexpr (StatelessSystem<Sys>) {
        const auto res_tuple = bind_system_resources<Sys>(world);
        invoke_system_with_res<Sys>(world.commands(), Entity{}, dt, res_tuple);
      } else {
        view_for<Sys>(world).template par_each<Sys>(dt);
      }
    }

    template <System Sys, typename WorldType>
    static EA_FORCE_INLINE void run_one_sync(WorldType& world, float dt) {
      ZoneScoped;
      constexpr eastl::string_view sys_name = gen::type_name<Sys>();
      ZoneName(sys_name.data(), sys_name.size());
      if constexpr (StatelessSystem<Sys>) {
        const auto res_tuple = bind_system_resources<Sys>(world);
        invoke_system_with_res<Sys>(world.commands(), Entity{}, dt, res_tuple);
      } else {
        view_for<Sys>(world).template each<Sys>(dt);
      }
    }
    // Single-system stage fast path (uses standard `par_each` directly)
    template <System OnlySys, typename... RestStages>
    struct StageRunner<true, gen::List<gen::List<OnlySys>, RestStages...>> {
      template <typename WorldType>
      static EA_FORCE_INLINE void run(WorldType& world, float dt) {
        ZoneScopedN("Pipeline::ParallelStage");
        run_one_par<OnlySys>(world, dt);
        StageRunner<true, gen::List<RestStages...>>::run(world, dt);
      }
    };

    // Multi-system non-conflicting stage sharing a single barrier
    template <
      System S1,
      System S2,
      System... MoreSys,
      typename... RestStages
    >
    struct StageRunner<
      true,
      gen::List<gen::List<S1, S2, MoreSys...>, RestStages...>
    > {
      template <typename WorldType>
      static EA_FORCE_INLINE void run(WorldType& world, float dt) {
        ZoneScopedN("Pipeline::ParallelStage");
        a_usize pending_jobs{0};
        core::JobQueue* local_queue = core::tls_local_queue;

        // Allocate per-system ArchetypeContext arenas on the stack so they
        // outlive `wait_jobs`
        auto exec_all = [&]<System... Sys>(gen::List<Sys...>) {
          eastl::fixed_vector<ViewChunkJob, 1024, true> shared_jobs;
          auto arenas = eastl::make_tuple(
            eastl::fixed_vector<
              typename decltype(view_for<Sys>(world))::ArchetypeContext,
              64,
              true
            >{}...
          );
          auto enqueue_or_run = [&]<usize I, System SysT>() {
            if constexpr (StatelessSystem<SysT>) {
              const auto res_tuple = bind_system_resources<SysT>(world);
              invoke_system_with_res<SysT>(
                world.commands(),
                Entity{},
                dt,
                res_tuple
              );
            } else {
              view_for<SysT>(world).template enqueue_par<SysT>(
                dt,
                local_queue,
                pending_jobs,
                eastl::get<I>(arenas),
                shared_jobs
              );
            }
          };
          [&]<usize... Is>(eastl::index_sequence<Is...>) {
            (enqueue_or_run.template operator()<Is, Sys>(), ...);
          }(eastl::make_index_sequence<sizeof...(Sys)>{});

          if (pending_jobs.load(MEM_RLX) > 0) {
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
    template <System... Sys>
    struct StageRunner<false, gen::List<Sys...>> {
      template <typename WorldType>
      static EA_FORCE_INLINE void run_flat(WorldType& world, float dt) {
        (run_one_sync<Sys>(world, dt), ...);
      }
    };
  };

} // export namespace ecs
