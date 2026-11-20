module;
#include <cstdint>

/**
 * Aggregate component definitions and entity archetype templates.
 */
export module components;
import aliases;
import generics;
using namespace gen;

export namespace ecs {
  namespace components {

    /** 3D world-space coordinates; prefer mutating `Velocity` over writing `Position` directly. */
    struct Position { float x, y, z; };

    /** 3D linear velocity integrated into `Position` each physics step. */
    struct Velocity { float dx, dy, dz; };

    /** Hit-point pool for damageable entities. */
    struct Health {
      unsigned int hp;
    };

    /** On-hit damage value carried by projectiles or hazards. */
    struct Damage {
      unsigned int hp;
    };

    /** Zero-field tag component marking entities tracked by debug logging. */
    struct DebugMarker {};

  }

  using namespace components;

  /** Controllable player entity archetype. */
  struct Player { using Components = List<Position, Velocity, Health, DebugMarker>; };

  /** Hostile NPC entity archetype. */
  struct Enemy { using Components = List<Position, Velocity, Health>; };

  /** Projectile entity archetype. */
  struct Bullet { using Components = List<Position, Velocity, Damage>; };
} // namespace ecs
