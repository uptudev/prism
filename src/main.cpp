#include <chrono>
#include <thread>

#include <EASTL/tuple.h>
#include <EASTL/unique_ptr.h>
#include <glm/glm.hpp>
#include <tracy/Tracy.hpp>

import core;
import debug;
import ecs;
import platform;
import render;

using namespace ecs;
using namespace ecs::components;
using namespace gen;
using namespace platform;

using GameWorld =
  WorldFromList<ArchetypeBuilder<Player, Enemy, Bullet>::type>::type;

int main() {
  auto logger = debug::Logger::create();
#ifdef TRACY_ENABLE
  tracy::SetThreadName("Main Thread");
  logger->debug("Waiting for tracy to connect on localhost:8086...").flush();
  while (!TracyIsConnected) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
#endif

  logger->debug("Creating window...");
  auto window = platform::Window::create(
    *logger,
    {.title = "Prism", .width = 1280, .height = 720}
  );
  if (!window->is_valid()) return 1;
  logger->success("Window created!");

  ecs::SpatialGrid grid{2.0f};
  auto game = core::Game<GameWorld>::create()
    .with_seed(42u)
    .with_fixed([](GameWorld& w, float fixed_dt) {
      ecs::Pipeline::run_par<ecs::systems::PrePhysicsSystems>(w, fixed_dt);
      w.resource<ecs::SpatialGrid>()
        .rebuild_and_query<ecs::systems::CollisionRules>(w);
      ecs::CollisionPipeline::accumulate<ecs::systems::CollisionRules>(w);

      // Consume latched edge-triggered inputs at the end of each fixed substep
      w.resource<platform::InputState>().consume_fixed_step();
    }, 120.0f)
    .with_sync([](GameWorld& w, float dt) {
      ecs::Pipeline::run_sync<gen::List<ecs::systems::CameraSyncSystem>>(w, dt);
      render::submit_world(
        *w.resource<eastl::unique_ptr<render::GpuDevice>>(),
        w,
        w.resource<render::CameraData>()
      );
    });

  (void)game.world().insert_resource<ecs::SpatialGrid>(2.0f);
  (void)game.world().insert_resource<render::CameraData>(
    render::make_camera(
      glm::vec3(0.0f, 0.0f, -180.0f), // Camera position
      glm::vec3(0.0f, 0.0f, 0.0f),    // Looking at origin
      glm::vec3(0.0f, 1.0f, 0.0f),    // World up
      60.0f,                          // 60-degree vertical FOV
      1280.0f / 720.0f,               // Window aspect ratio
      0.1f,                           // Near plane
      2000.0f                         // Far plane
    )
  );

  // Pre-reserve archetype storage to avoid startup reallocations
  game.world()
    .get_archetype<ListToArchetype<Enemy::Components>::type>()
    .reserve(187'500);
  game.world()
    .get_archetype<ListToArchetype<Bullet::Components>::type>()
    .reserve(62'500);

  auto& rng = game.world().rng();

  for (int i = 0; i < 250'000; ++i) {
    float px = rng.range_f32(-120.0f, 120.0f);
    float py = rng.range_f32(-70.0f, 70.0f);
    float pz = rng.range_f32(-70.0f, 70.0f);
    float vx = rng.range_f32(-4.0f, 4.0f);
    float vy = rng.range_f32(-4.0f, 4.0f);
    float vz = rng.range_f32(-4.0f, 4.0f);

    if (i % 4 == 0) {
      (void)game.world().spawn<Bullet>(
        Position{px, py, pz},
        Velocity{vx * 1.5f, vy * 1.5f, vz * 1.5f},
        Damage{1},
        BoundingSphere{0.08f},
        NoAccum{}
      );
    } else {
      (void)game.world().spawn<Enemy>(
        Position{px, py, pz},
        Velocity{vx, vy, vz},
        Health{10'000}, // High HP so spheres stay alive during benchmark
        BoundingSphere{0.30f},
        DamageAccum{0}
      );
    }
  }

  auto& win_state = game.world().insert_resource<platform::WindowState>();
  auto& input = game.world().insert_resource<platform::InputState>();
  auto& gpu_state =
    game.world().insert_resource<eastl::unique_ptr<render::GpuDevice>>(
      render::GpuDevice::create(
        *window,
        game.thread_pool(),
        *logger,
        render::GpuConfig{
          .debug_mode = true,
          .vsync = false,
        }
      )
    );
  if (!gpu_state->is_valid()) return 1;

  // Spawn the controllable Player entity directly into the World
  [[maybe_unused]]
  const Entity player = game.world().spawn<Player>(
    Position{0.0f, 0.0f, -180.0f},
    Velocity{0.0f, 0.0f, 0.0f},
    BoundingSphere{1.0f},
    CameraLook{}
  );

  bool cursor_captured = false;
  while (!win_state.should_close) {
    window->poll_events(win_state, input);

    auto& player_arch =
      game.world().get_archetype<ListToArchetype<Player::Components>::type>();
    if (player_arch.count > 0) {
      auto [yaw, pitch, speed, sprint, sens, fov, near_p, far_p, captured] =
        player_arch.template get_row<CameraLook>().get(0);
      if (input.is_frame_key_pressed(platform::Key::Escape)) {
        if (captured) {
          captured = false;
        } else {
          break;
        }
      }
      if (captured != cursor_captured) {
        cursor_captured = captured;
        window->set_relative_mouse_mode(cursor_captured);
      }
    }

    game.step();
  }
  return 0;
}
