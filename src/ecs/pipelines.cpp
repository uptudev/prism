module;
#include <EABase/eabase.h>
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>

/**
 * Compile-time system pipeline unrolling for parallel and synchronous execution.
 */
export module pipelines;
import generics;
import entities;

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
        (unpack_system_signature<Parallel, Sys>(world, dt), ...);
      }
    };

    template <bool Parallel, typename SystemType, typename WorldType>
    static EA_FORCE_INLINE void unpack_system_signature(WorldType& world, float dt) {
      unpack_system_execution<Parallel, SystemType>(world, dt, typename SystemType::Components{});
    }

    template <bool Parallel, typename SystemType, typename WorldType, typename... Cs>
    static EA_FORCE_INLINE void unpack_system_execution(WorldType& world, float dt, gen::List<Cs...>) {
      if constexpr (Parallel) {
        world.template view<Cs...>().template par_each<SystemType>(dt);
      } else {
        auto cmd = world.commands();
        // probe optional `cmd` and `entity` leading parameters in priority order
        auto dispatch = [cmd, dt](ecs::Entity entity, auto&&... components) {
          if constexpr (requires { SystemType::update(cmd, entity, components..., dt); }) {
            SystemType::update(cmd, entity, components..., dt);
          } else if constexpr (requires { SystemType::update(cmd, components..., dt); }) {
            SystemType::update(cmd, components..., dt);
          } else if constexpr (requires { SystemType::update(entity, components..., dt); }) {
            SystemType::update(entity, components..., dt);
          } else {
            SystemType::update(components..., dt);
          }
        };
        world.template view<Cs...>().each(dispatch);
      }
    }
  };
} // namespace ecs
