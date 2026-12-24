module;

#include <atomic>
#include <concepts>
#include <type_traits>

#include <EASTL/tuple.h>
#include <EASTL/type_traits.h>
#include <EABase/eabase.h>

/**
 * Aggregate component definitions and entity archetype templates.
 */
export module components;
import aliases;
import generics;
using namespace gen;

export namespace ecs {

  /// Movable SoA-compatible scalar wrapper exposing only atomic RMW operations.
  template <typename T>
  requires (std::is_arithmetic_v<T> && std::atomic<T>::is_always_lock_free)
  struct AtomicSlot {
    T val{};

    constexpr AtomicSlot() noexcept {}
    constexpr AtomicSlot(T v) noexcept : val(v) {}

    // Allow copy/move for Archetype::spawn, reserve, and swap_and_pop
    constexpr AtomicSlot(const AtomicSlot&) noexcept = default;
    constexpr AtomicSlot& operator=(const AtomicSlot&) noexcept = default;
    constexpr AtomicSlot(AtomicSlot&&) noexcept = default;
    constexpr AtomicSlot& operator=(AtomicSlot&&) noexcept = default;

    // Ban accidental non-atomic read-modify-write syntax
    AtomicSlot& operator+=(T) = delete;
    AtomicSlot& operator-=(T) = delete;

    EA_FORCE_INLINE T fetch_add(
      T arg,
      std::memory_order order = std::memory_order_relaxed
    ) const noexcept {
      return std::atomic_ref<T>(const_cast<T&>(val)).fetch_add(arg, order);
    }

    EA_FORCE_INLINE T fetch_sub(
      T arg,
      std::memory_order order = std::memory_order_relaxed
    ) const noexcept {
      return std::atomic_ref<T>(const_cast<T&>(val)).fetch_sub(arg, order);
    }

    EA_FORCE_INLINE void fetch_max(
      T arg,
      std::memory_order order = std::memory_order_relaxed
    ) const noexcept {
      std::atomic_ref<T> ref(const_cast<T&>(val));
      T prev = ref.load(std::memory_order_relaxed);
      while (prev < arg && !ref.compare_exchange_weak(prev, arg, order)) {}
    }

    [[nodiscard]] EA_FORCE_INLINE T load(
      std::memory_order order = std::memory_order_relaxed
    ) const noexcept {
      return std::atomic_ref<const T>(val).load(order);
    }

    EA_FORCE_INLINE void store(
      T desired,
      std::memory_order order = std::memory_order_relaxed
    ) const noexcept {
      std::atomic_ref<T>(const_cast<T&>(val)).store(desired, order);
    }

    EA_FORCE_INLINE T exchange(
      T desired,
      std::memory_order order = std::memory_order_relaxed
    ) const noexcept {
      return std::atomic_ref<T>(const_cast<T&>(val)).exchange(desired, order);
    }
  };

  template <typename T>
  struct IsAtomicSlot : eastl::false_type {};

  template <typename T>
  struct IsAtomicSlot<AtomicSlot<T>> : eastl::true_type {};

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
      AtomicSlot<unsigned int> hp;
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
