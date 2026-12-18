module;
#include <EABase/eabase.h>

/**
 * Compile-time system pipeline unrolling for parallel and synchronous execution.
 */
export module pipelines;
import generics;

export namespace ecs {
  /**
   * Unrolls a `gen::List` of stateless system structs at compile time and
   * dispatches each system over matching archetype views.
   */
  class Pipeline {
  public:
    /** Dispatches every system in `SystemList` sequentially, parallelizing each system's chunk iteration. */
    template <typename SystemList, typename WorldType>
    static EA_FORCE_INLINE void run_par(WorldType& world, float dt) {
      Runner<true, SystemList>::run(world, dt);
    }

    /** Executes every system in `SystemList` inline on the calling thread. */
    template <typename SystemList, typename WorldType>
    static EA_FORCE_INLINE void run_sync(WorldType& world, float dt) {
      Runner<false, SystemList>::run(world, dt);
    }

  private:
    template <bool Parallel, typename SystemList>
    struct Runner;

    template <bool Parallel, typename... Sys>
    struct Runner<Parallel, gen::List<Sys...>> {
      template <typename WorldType>
      static EA_FORCE_INLINE void run(WorldType& world, float dt) {
        (dispatch<Parallel, Sys>(world, dt), ...);
      }
    };

    template <bool Parallel, typename SystemType, typename WorldType>
    static EA_FORCE_INLINE void dispatch(WorldType& world, float dt) {
      if constexpr (requires { typename SystemType::Filter; }) {
        execute_system<Parallel, SystemType>(world, dt, typename SystemType::Components{}, typename SystemType::Filter{});
      } else {
        execute_system<Parallel, SystemType>(world, dt, typename SystemType::Components{}, gen::List<>{});
      }
    }

    template <bool Parallel, typename SystemType, typename WorldType, typename... Cs, typename... Filters>
    static EA_FORCE_INLINE void execute_system(WorldType& world, float dt, gen::List<Cs...>, gen::List<Filters...>) {
      if constexpr (Parallel) {
        world.template view<Cs..., Filters...>().template par_each<SystemType>(dt);
      } else {
        world.template view<Cs..., Filters...>().template each<SystemType>(dt);
      }
    }
  };
} // namespace ecs
