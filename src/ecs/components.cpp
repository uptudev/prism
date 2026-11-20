module;
#include <cstdint>
export module components;
import aliases;
import generics;
using namespace gen;
export namespace ecs {
  namespace components {

    /**
     * Position
     *
     * A 3D vector denoting where an Entity is on a given frame. Mutating
     * this value directly causes jittery movement, so use `Velocity` instead
     * in 99% of use cases
     */
    struct Position { float x, y, z; };

    /**
     * ecs::components::Velocity
     *
     * Denotes a moveable Entity. Velocity is applied every frame during the
     * physics calculation step.
     */
    struct Velocity { float dx, dy, dz; };

    struct Health {
      unsigned int hp;
    };

    struct Damage {
      unsigned int hp;
    };

    struct DebugMarker {};

  }

  using namespace components;

  struct Player { using Components = List<Position, Velocity, Health, DebugMarker>; };
  struct Enemy { using Components = List<Position, Velocity, Health>; };
  struct Bullet { using Components = List<Position, Velocity, Damage>; };
} // namespace ecs
