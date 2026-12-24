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
      const DamageAccum& victim_accum
    ) noexcept {
      victim_accum.hp.fetch_add(dmg.hp, MEM_RLX);
    }

    struct OtherApply {
      WITH(Health, DamageAccum)
      READS(DamageAccum)
      WRITES(Health, DamageAccum)
      DO(Health& hp, DamageAccum& accum, float) {
        const unsigned int total = accum.hp.exchange(0u, MEM_RLX);
        hp.hp = (hp.hp > total) ? (hp.hp - total) : 0u;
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
  using PrePhysicsSystems = List<
    PlayerInputSystem,
    MovementSystem,
    DamageRule::OtherApply,
    DeathSystem
  >;

  /// Compile-time list of active narrow-phase collision rules.
  using CollisionRules = List<DamageRule>;

} // export namespace ecs::systems
