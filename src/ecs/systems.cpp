module;
#include "EABase/eabase.h"
#include <EASTL/tuple.h>

#define DO(...) EA_FORCE_INLINE static void update(__VA_ARGS__)
#define WITH(...) using Components = gen::List<__VA_ARGS__>;

/**
 * Stateless ECS systems and system-group type lists.
 */
export module system;
import aliases;
import archetypes;
import components;
import entities;
import world;
import generics;

using namespace gen;
using namespace ecs::components;

export namespace ecs::systems {

  /** Integrates `Position` by `Velocity * dt` across all movable entities. */
  struct MovementSystem {
    WITH(Position, Velocity)
    DO(ecs::Ref<Position> pos, ecs::Ref<Velocity> vel, float dt) {
      auto& [x, y, z] = pos;
      auto& [dx, dy, dz] = vel;
      x += dx * dt;
      y += dy * dt;
      z += dz * dt;
    }
  };

  /**
   * Recycles bullets that cross the right boundary (`x > 1.667f`) via deferred
   * destroy + respawn on the active worker's command bucket.
   *
   * WorldType is known at compile time, but not yet, so `world` is auto&.
   * This is eldritch yet the C++ compiler loves it.
   */
  struct BulletCleanupSystem {
    WITH(Position, Damage)
    DO(ecs::Commands cmd, ecs::Entity entity, ecs::Ref<Position> pos, Damage&, float) {
      auto& [x, y, z] = pos;
      if (x > 1.667f) {
        cmd.destroy(entity);
        cmd.spawn<Bullet>(
          Position{0.0f, y, z},
          Velocity{1.0f, 1.0f, 0.0f},
          Damage{1}
        );
      }
    }
  };

  /** Ordered physics update pipeline executed each frame. */
  using PhysicsSystems = List<MovementSystem, BulletCleanupSystem>;

} // namespace ecs::systems

#undef DO
#undef WITH
