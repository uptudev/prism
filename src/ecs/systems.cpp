module;
#include "EABase/eabase.h"
#include <EASTL/tuple.h>
#include <atomic>

#define NO_VEC static constexpr bool kNoVectorize = true;
#define DO(...) EA_FORCE_INLINE static void update(__VA_ARGS__)
#define WITH(...) using Components = gen::List<__VA_ARGS__>;
#define FILTER(...) using Filter = gen::List<__VA_ARGS__>;

/**
 * Stateless ECS systems and system-group type lists.
 */
export module system;
import aliases;
import archetypes;
import collisions;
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

  // /**
  //  * Recycles bullets that cross the right boundary (`x > 1.667f`) via deferred
  //  * destroy + respawn on the active worker's command bucket.
  //  *
  //  * WorldType is known at compile time, but not yet, so `world` is auto&.
  //  * This is eldritch yet the C++ compiler loves it.
  //  */
  // struct BulletCleanupSystem {
  //   WITH(Position, Damage)
  //   DO(ecs::Commands cmd, ecs::Entity entity, ecs::Ref<Position> pos, Damage&, float) {
  //     auto& [x, y, z] = pos;
  //     if (x > 200.0f) {
  //       cmd.destroy(entity);
  //       cmd.spawn<Bullet>(
  //         Position{0.0f, y, z},
  //         Velocity{1.0f, 1.0f, 0.0f},
  //         Damage{1},
  //         BoundingSphere{0.1f},
  //         NoAccum{}
  //       );
  //     }
  //   }
  // };

  /**
   * Generic asymmetric collision rule: sums incoming `Damage` into `DamageAccum`
   * during sync, then applies total damage and destroys dead entities in parallel.
   */
  struct DamageRule {
    using SelfRead   = List<Damage>;
    using OtherRead  = List<Health>;
    using SelfAccum  = NoAccum;
    using OtherAccum = DamageAccum;

    static void evaluate(
      const ContactInfo&,
      const Damage& dmg,
      const Health&,
      NoAccum,
      DamageAccum& victim_accum
    ) noexcept {
      std::atomic_ref<unsigned int>(victim_accum.hp).fetch_add(dmg.hp, mem_rlx);
    }

    struct OtherApply {
      WITH(Health)
      DO(Health& hp, DamageAccum& accum, float) {
        hp.hp = (hp.hp > accum.hp) ? (hp.hp - accum.hp) : 0;
        accum.hp = 0;
      }
    };
  };

  struct DeathSystem {
    WITH(Health)
    NO_VEC DO(ecs::Commands cmd, ecs::Entity entity, const Health& hp, float) {
      if (hp.hp == 0) [[unlikely]] cmd.destroy(entity);
    }
  };

  /** Ordered physics update pipeline executed each frame. */
  using PhysicsSystems = List<MovementSystem/*, BulletCleanupSystem */>;
  using CollisionRules = List<DamageRule>;
  using CleanupSystems = List<DeathSystem>;

} // namespace ecs::systems

#undef NO_VEC
#undef DO
#undef WITH
#undef FILTER
