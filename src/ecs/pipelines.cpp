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
        (execute_system<Parallel, Sys>(world, dt, typename Sys::Components{}), ...);
      }
    };

    template <bool Parallel, typename SystemType, typename WorldType, typename... Cs>
    static EA_FORCE_INLINE void execute_system(WorldType& world, float dt, gen::List<Cs...>) {
      if constexpr (Parallel) {
        world.template view<Cs...>().template par_each<SystemType>(dt);
      } else {
        world.template view<Cs...>().template each<SystemType>(dt);
      }
    }
  };
} // namespace ecs
