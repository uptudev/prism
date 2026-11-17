module;
#include <cstdint>
export module components;
import aliases;
export namespace ecs {
  namespace components {

    /**
     * Position
     *
     * A 3D vector denoting where an Entity is on a given frame. Mutating
     * this value directly causes jittery movement, so use `Velocity` instead
     * in 99% of use cases
     */
    struct Position {
      float x;
      float y;
      float z;
      float padding_;
    };

    /**
     * ecs::components::Velocity
     *
     * Denotes a moveable Entity. Velocity is applied every frame during the
     * physics calculation step.
     */
    struct Velocity {
      float dx;
      float dy;
      float dz;
      float padding_;
    };

    struct Health {
      unsigned int hp;
    };

    struct Damage {
      unsigned int hp;
    };

    struct DebugMarker {};

  }
} // namespace ecs
