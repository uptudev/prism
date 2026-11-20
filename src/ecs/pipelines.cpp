module;
#include <EABase/eabase.h>
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>

export module pipelines;
import generics;
import entities;

export namespace ecs {
  /**
   * ecs::Pipeline
   *
   * A pure compile-time static aggregation runner.
   * Completely unrolls a gen::List of stateless System structs.
   */
  class Pipeline {
  public:
    template <typename SystemList, typename WorldType>
    static EA_FORCE_INLINE void run_par(WorldType& world, float dt) {
      Runner<true, SystemList>::run(world, dt);
    }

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
        auto dispatch = [&world, dt](ecs::Entity entity, auto&&... components) {
          if constexpr (requires { SystemType::update(world, entity, components..., dt); }) {
            SystemType::update(world, entity, components..., dt);
          } else if constexpr (requires { SystemType::update(world, components..., dt); }) {
            SystemType::update(world, components..., dt);
          } else if constexpr (requires { SystemType::update(entity, components..., dt); }) {
            SystemType::update(entity, components..., dt);
          } else {
            SystemType::update(components..., dt);
          }        };
        world.template view<Cs...>().each(dispatch);
      }
    }
  };
} // namespace ecs
