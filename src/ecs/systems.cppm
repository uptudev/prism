module;
#include <atomic>
#include <cmath>

#if defined(__x86_64__) || defined(_M_X64) || \
    defined(__i386__) || defined(_M_IX86)
  #include <immintrin.h>
#elif defined(__ARM_NEON) || defined(__aarch64__)
  #include <arm_neon.h>
#endif

#include <EABase/eabase.h>
#include "EABase/config/eacompilertraits.h"
#include <EASTL/tuple.h>
#include <glm/glm.hpp>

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
import gpu;
import window;
import world;

using namespace gen;
using namespace ecs::components;

namespace {

  /// Fast reciprocal square root (`1 / sqrt(x)`) with 1 Newton-Raphson step.
  [[nodiscard]] EA_FORCE_INLINE float fast_inv_sqrt(float x) noexcept {
#if defined(__AVX2__)
    const __m128 vx = _mm_set_ss(x);
    const __m128 est = _mm_rsqrt_ss(vx);
    // One Newton-Raphson iteration via FMA: est * (1.5 - 0.5 * x * est * est)
    const __m128 half_x = _mm_mul_ss(_mm_set_ss(0.5f), vx);
    const __m128 est_sq = _mm_mul_ss(est, est);
    const __m128 nr =
      _mm_mul_ss(est, _mm_fnmadd_ss(half_x, est_sq, _mm_set_ss(1.5f)));
    return _mm_cvtss_f32(nr);

#elif defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
    const __m128 vx = _mm_set_ss(x);
    const __m128 est = _mm_rsqrt_ss(vx);
    // One Newton-Raphson iteration: est * (1.5 - 0.5 * x * est * est)
    const __m128 half_x = _mm_mul_ss(_mm_set_ss(0.5f), vx);
    const __m128 three_halves = _mm_set_ss(1.5f);
    const __m128 nr = _mm_mul_ss(
      est,
      _mm_sub_ss(three_halves, _mm_mul_ss(half_x, _mm_mul_ss(est, est)))
    );
    return _mm_cvtss_f32(nr);

#elif defined(__ARM_NEON) || defined(__aarch64__)
    const float32x2_t vx = vdup_n_f32(x);
    float32x2_t est = vrsqrte_f32(vx);
    // `vrsqrts_f32(a, b)` computes `(3.0 - a * b) * 0.5` in a single hardware op
    est = vmul_f32(est, vrsqrts_f32(vmul_f32(vx, est), est));
    return vget_lane_f32(est, 0);

#else
    return 1.0f / std::sqrt(x);
#endif
  }

} // namespace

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

  [[nodiscard]] inline glm::vec3 look_forward (
    float yaw_deg,
    float pitch_deg
  ) noexcept {
    const float yaw_rad = glm::radians(yaw_deg);
    const float pitch_rad = glm::radians(pitch_deg);
    const float cos_pitch = std::cos(pitch_rad);
    return glm::normalize(glm::vec3(
      std::cos(yaw_rad) * cos_pitch,
      std::sin(pitch_rad),
      std::sin(yaw_rad) * cos_pitch
    ));
  }

  /**
   * Drives `Velocity` and `CameraLook` orientation on player-controlled
   * entities from WASD + mouse input.
   */
  struct PlayerInputSystem {
    WITH(Velocity, CameraLook)
    READS(CameraLook)
    WRITES(Velocity, CameraLook)
    DO(
      ecs::Ref<Velocity> vel,
      ecs::Ref<CameraLook> look,
      ecs::Res<platform::InputState> input,
      ecs::Res<platform::WindowState> win,
      float
    ) {
      auto& [dx, dy, dz] = vel;
      auto& [
        yaw_deg, pitch_deg, move_speed, sprint_mult,
        sensitivity, fov_deg, near_plane, far_plane, captured
      ] = look;
      const auto& in = input.get();

      if (in.is_frame_mouse_pressed(platform::MouseButton::Left)) {
        captured = true;
      }
      if (!win.get().focused) {
        captured = false;
      }

      if (captured) {
        yaw_deg += in.frame_mouse_dx * sensitivity;
        pitch_deg -= in.frame_mouse_dy * sensitivity;
        if (pitch_deg > 89.0f) pitch_deg = 89.0f;
        if (pitch_deg < -89.0f) pitch_deg = -89.0f;
      }

      const glm::vec3 fwd = look_forward(yaw_deg, pitch_deg);
      constexpr glm::vec3 WORLD_UP{0.0f, 1.0f, 0.0f};
      const glm::vec3 right = glm::normalize(glm::cross(fwd, WORLD_UP));

      float speed = move_speed;
      if (in.is_key_down(platform::Key::LShift)) {
        speed *= sprint_mult;
      }

      glm::vec3 move_dir{0.0f};
      if (in.is_key_down(platform::Key::W)) move_dir += fwd;
      if (in.is_key_down(platform::Key::S)) move_dir -= fwd;
      if (in.is_key_down(platform::Key::D)) move_dir += right;
      if (in.is_key_down(platform::Key::A)) move_dir -= right;
      if (
        in.is_key_down(platform::Key::E) ||
        in.is_key_down(platform::Key::Space)
      ) {
        move_dir += WORLD_UP;
      }
      if (
        in.is_key_down(platform::Key::Q) ||
        in.is_key_down(platform::Key::LCtrl)
      ) {
        move_dir -= WORLD_UP;
      }

      if (glm::dot(move_dir, move_dir) > 0.0f) {
        const glm::vec3 v = glm::normalize(move_dir) * speed;
        dx = v.x;
        dy = v.y;
        dz = v.z;
      } else {
        dx = 0.0f;
        dy = 0.0f;
        dz = 0.0f;
      }
    }
  };

  /**
   * Projects the active `Player` entity's `Position` and `CameraLook` into
   * the GPU `CameraData` uniform resource.
   */
  struct CameraSyncSystem {
    WITH(Position, CameraLook)
    READS(Position, CameraLook)
    WRITES()
    DO(
      ecs::Ref<Position> pos,
      ecs::Ref<CameraLook> look,
      ecs::Res<platform::WindowState> win,
      ecs::ResMut<render::CameraData> gpu_cam,
      float
    ) {
      auto& [x, y, z] = pos;
      auto& [
        yaw_deg, pitch_deg, move_speed, sprint_mult,
        sensitivity, fov_deg, near_plane, far_plane, captured
      ] = look;
      const auto& w = win.get();

      const float aspect = (w.fb_height > 0)
        ? (static_cast<float>(w.fb_width) / static_cast<float>(w.fb_height))
        : (1280.0f / 720.0f);

      const glm::vec3 eye{x, y, z};
      const glm::vec3 fwd = look_forward(yaw_deg, pitch_deg);
      constexpr glm::vec3 WORLD_UP{0.0f, 1.0f, 0.0f};

      gpu_cam.get() = render::make_camera(
        eye,
        eye + fwd,
        WORLD_UP,
        fov_deg,
        aspect,
        near_plane,
        far_plane
      );
    }
  };

  // /// Applies incoming `Damage` from overlapping `Other` entities directly to `Self`.
  // struct DamageRule {
  //   using SelfRead = List<>;
  //   using OtherRead = List<Damage>;
  //   using SelfWrite = List<Health>;

  //   static void evaluate(
  //     const ContactInfo&,
  //     const Damage& dmg,
  //     Health& hp
  //   ) noexcept {
  //     hp.hp = (hp.hp > dmg.hp) ? (hp.hp - dmg.hp) : 0;
  //   }
  // };

  // /// Destroys entities whose `Health` reaches zero and emits `DeathEvent`.
  // struct DeathSystem {
  //   struct DeathEvent {
  //     ecs::Entity entity;
  //   };

  //   WITH(Health)
  //   READS(Health)
  //   WRITES()
  //   WRITES_EVENT(DeathEvent)
  //   NO_VEC
  //   DO(
  //     ecs::Commands cmd,
  //     ecs::Entity entity,
  //     const Health& hp,
  //     ecs::EventWriter<DeathEvent> died,
  //     float
  //   ) {
  //     if (hp.hp == 0) [[unlikely]] {
  //       cmd.destroy(entity);
  //       died.send(DeathEvent{entity});
  //     }
  //   }
  // };

  /**
   * Symmetric self-mutating hard-body sphere collision rule.
   * Each colliding entity resolves its own elastic velocity impulse and
   * penetration separation bias while reading its neighbor's state.
   */
  struct HardBodyRule {
    using SelfRead = List<Position>;
    using OtherRead = List<Position, Velocity>;
    using SelfWrite = List<Velocity>;

    static constexpr float RESTITUTION = 0.85f;
    static constexpr float SEPARATION_BIAS = 12.0f;

    static void evaluate(
      const ContactInfo& contact,
      ecs::Ref<Position> self_pos,
      ecs::Ref<Position> other_pos,
      ecs::Ref<Velocity> other_vel,
      ecs::Ref<Velocity> self_vel
    ) noexcept {
      auto [ax, ay, az] = self_pos;
      auto [bx, by, bz] = other_pos;
      auto [bdx, bdy, bdz] = other_vel;
      auto& [adx, ady, adz] = self_vel;

      const float rx = ax - bx;
      const float ry = ay - by;
      const float rz = az - bz;

      // Guard against exact center overlap (`dist_sq <= 1e-12f`)
      float nx = 0.0f;
      float ny = 1.0f;
      float nz = 0.0f;
      float dist = 0.0f;
      if (contact.dist_sq > 1e-12f) [[likely]] {
        const float inv_dist = fast_inv_sqrt(contact.dist_sq);
        dist = contact.dist_sq * inv_dist;
        nx = rx * inv_dist;
        ny = ry * inv_dist;
        nz = rz * inv_dist;
      }

      // Relative velocity along contact normal (negative = approaching)
      const float rel_vn =
        (adx - bdx) * nx + (ady - bdy) * ny + (adz - bdz) * nz;

      float impulse = 0.0f;
      if (rel_vn < 0.0f) {
        impulse -= 0.5f * (1.0f + RESTITUTION) * rel_vn;
      }

      // Add positional separation bias so overlapping spheres push apart
      const float penetration = contact.r_sum - dist;
      if (penetration > 0.0f) {
        impulse += SEPARATION_BIAS * penetration;
      }

      adx += nx * impulse;
      ady += ny * impulse;
      adz += nz * impulse;
    }
  };

  /**
   * Infinite-mass hard-body collision rule for dynamic spheres hitting `Static`
   * obstacles (skips reading `Other` velocity and applies full restitution).
   */
  struct StaticHardBodyRule {
    using SelfRead = List<Position>;
    using OtherRead = List<Position, Static>;
    using SelfWrite = List<Velocity>;

    static constexpr float RESTITUTION = 0.85f;
    static constexpr float SEPARATION_BIAS = 20.0f;

    static void evaluate(
      const ContactInfo& contact,
      ecs::Ref<Position> self_pos,
      ecs::Ref<Position> other_pos,
      ecs::Ref<Velocity> self_vel
    ) noexcept {
      auto [ax, ay, az] = self_pos;
      auto [bx, by, bz] = other_pos;
      auto& [adx, ady, adz] = self_vel;

      const float rx = ax - bx;
      const float ry = ay - by;
      const float rz = az - bz;

      float nx = 0.0f;
      float ny = 1.0f;
      float nz = 0.0f;
      float dist = 0.0f;
      if (contact.dist_sq > 1e-12f) [[likely]] {
        const float inv_dist = fast_inv_sqrt(contact.dist_sq);
        dist = contact.dist_sq * inv_dist;
        nx = rx * inv_dist;
        ny = ry * inv_dist;
        nz = rz * inv_dist;
      }

      const float rel_vn = adx * nx + ady * ny + adz * nz;
      float impulse = 0.0f;
      if (rel_vn < 0.0f) {
        impulse -= (1.0f + RESTITUTION) * rel_vn;
      }

      const float penetration = contact.r_sum - dist;
      if (penetration > 0.0f) {
        impulse += SEPARATION_BIAS * penetration;
      }

      adx += nx * impulse;
      ady += ny * impulse;
      adz += nz * impulse;
    }
  };


  /// Ordered physics update pipeline executed each frame.
  using PrePhysicsSystems = List<
    PlayerInputSystem,
    MovementSystem
    // DamageRule::OtherApply,
    // DeathSystem
  >;

  /// Compile-time list of active narrow-phase collision rules.
  using CollisionRules = List<
    // DamageRule
    HardBodyRule,
    StaticHardBodyRule
  >;

} // export namespace ecs::systems
