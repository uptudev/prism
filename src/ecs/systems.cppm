module;
#include <atomic>
#include <cmath>

#include <EABase/eabase.h>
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
      const float dist = std::sqrt(contact.dist_sq);

      // Guard against exact center overlap
      float nx = 0.0f;
      float ny = 1.0f;
      float nz = 0.0f;
      if (dist > 1e-6f) [[likely]] {
        const float inv_dist = 1.0f / dist;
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
    HardBodyRule
  >;

} // export namespace ecs::systems
