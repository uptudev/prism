module;
#include "EABase/eabase.h"
#include <tuple>

#define DO(...) EA_FORCE_INLINE static void update(__VA_ARGS__)
#define WITH(...) using Components = gen::List<__VA_ARGS__>;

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

  struct BulletCleanupSystem {
    WITH(Position, Damage)
    DO(auto& world, ecs::Entity entity, ecs::Ref<Position> pos, Damage&, float) {
      auto& [x, y, z] = pos;
      if (x > 1.667f) {
        world.defer_destroy(entity);
        world.template defer_spawn<Bullet>(
          Position{0.0f, y, z},
          Velocity{1.0f, 1.0f, 0.0f},
          Damage{1}
        );
      }
    }
  };

  using PhysicsSystems = List<MovementSystem, BulletCleanupSystem>;

} // namespace ecs
