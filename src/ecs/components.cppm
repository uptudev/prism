module;
/**
 * Aggregate component definitions and entity archetype templates.
 */
export module components;
import aliases;
import generics;
using namespace gen;

export namespace ecs {
  namespace components {

    /**
     * 3D world-space coordinates; prefer mutating `Velocity` over writing
     * `Position` directly.
     */
    struct Position {
      float x;
      float y;
      float z;
    };

    /// 3D linear velocity integrated into `Position` each physics step.
    struct Velocity {
      float dx;
      float dy;
      float dz;
    };

    /// Hit-point pool for damageable entities.
    struct Health {
      unsigned int hp;
    };

    /// On-hit damage value carried by projectiles or hazards.
    struct Damage {
      unsigned int hp;
    };

    /// Compile-time baked bounding sphere.
    struct BoundingSphere {
      float radius;
    };

    /// Accumulation placeholder for asymmetric collision rules.
    struct NoAccum {};

    /// Accumulated damage buffer applied during narrow-phase resolution.
    struct DamageAccum {
      unsigned int hp;
    };

    /// First-person camera orientation and movement tuning for player entities.
    struct CameraLook {
      float yaw_deg = 90.0f; // Facing +Z toward origin from -180
      float pitch_deg = 0.0f;
      float move_speed = 60.0f;
      float sprint_multiplier = 3.0f;
      float sensitivity = 0.12f;
      float fov_deg = 60.0f;
      float near_plane = 0.1f;
      float far_plane = 2000.0f;
      bool captured = false;
    };
  }

  using namespace components;

  /// Controllable player entity archetype.
  struct Player {
    using Components = List<Position, Velocity, BoundingSphere, CameraLook>;
  };

  /// Hostile NPC entity archetype.
  struct Enemy {
    using Components =
      List<Position, Velocity, Health, BoundingSphere, DamageAccum>;
  };

  /// Projectile entity archetype.
  struct Bullet {
    using Components =
      List<Position, Velocity, Damage, BoundingSphere, NoAccum>;
  };

} // export namespace ecs
