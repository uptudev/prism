module;
#include <atomic>

#include <EABase/eabase.h>
#include <EASTL/tuple.h>

#include "../core/macros.hpp"

/**
 * Stateless ECS systems and system-group type lists.
 */
export module system;
import aliases;
import archetypes;
import collisions;
import components;
import entities;
import generics;
import world;

using namespace gen;
using namespace ecs::components;

export namespace ecs::systems {

  /// Integrates `Position` by `Velocity * dt` across all movable entities.
  struct MovementSystem {
    WITH(Position, Velocity)
    READS(Velocity)
    WRITES(Position)
    DO(ecs::Ref<Position> pos, ecs::Ref<Velocity> vel, float dt) {
      auto& [x, y, z] = pos;
      auto& [dx, dy, dz] = vel;
      x += dx * dt;
      y += dy * dt;
      z += dz * dt;
    }
  };

  /**
   * Generic asymmetric collision rule: sums incoming `Damage` into
   * `DamageAccum` during accumulation, then applies total damage in parallel.
   */
  struct DamageRule {
    using SelfRead = List<Damage>;
    using OtherRead = List<Health>;
    using SelfAccum = NoAccum;
    using OtherAccum = DamageAccum;

    static void evaluate(
      const ContactInfo&,
      const Damage& dmg,
      const Health&,
      NoAccum,
      DamageAccum& victim_accum
    ) noexcept {
      std::atomic_ref<unsigned int>(victim_accum.hp).fetch_add(dmg.hp, MEM_RLX);
    }

    struct OtherApply {
      WITH(Health, DamageAccum)
      READS(DamageAccum)
      WRITES(Health, DamageAccum)
      DO(Health& hp, DamageAccum& accum, float) {
        hp.hp = (hp.hp > accum.hp) ? (hp.hp - accum.hp) : 0;
        accum.hp = 0;
      }
    };
  };

  /// Destroys entities whose `Health` reaches zero and emits `DeathEvent`.
  struct DeathSystem {
    struct DeathEvent {
      ecs::Entity entity;
    };

    WITH(Health)
    READS(Health)
    WRITES()
    WRITES_EVENT(DeathEvent)
    NO_VEC
    DO(
      ecs::Commands cmd,
      ecs::Entity entity,
      const Health& hp,
      ecs::EventWriter<DeathEvent> died,
      float
    ) {
      if (hp.hp == 0) [[unlikely]] {
        cmd.destroy(entity);
        died.send(DeathEvent{entity});
      }
    }
  };

  /// Ordered physics update pipeline executed each frame.
  using PrePhysicsSystems =
    List<MovementSystem, DamageRule::OtherApply, DeathSystem>;

  /// Compile-time list of active narrow-phase collision rules.
  using CollisionRules = List<DamageRule>;

} // export namespace ecs::systems
