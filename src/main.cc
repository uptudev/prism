#include <atomic>
#include <tuple>

import core;
import debug;
import ecs;

using namespace ecs::components;
using namespace gen;

// Archetype declarations
struct Player { using Components = List<Position, Velocity, Health, DebugMarker>; };
struct Enemy { using Components = List<Position, Velocity, Health>; };
struct Bullet { using Components = List<Position, Velocity, Damage>; };

struct MovementSystem {
  using Components = List<Position, Velocity>;

  __forceinline static void update(ecs::Ref<Position> pos, ecs::Ref<Velocity> vel, float dt) {
    auto& [x, y, z] = pos;
    auto& [dx, dy, dz] = vel;
    x += dx * dt;
    y += dy * dt;
    z += dz * dt;
  }
};

using PhysicsSystems = List<MovementSystem>;
using GameWorld = ecs::WorldFromList<ecs::ArchetypeBuilder<Player, Enemy, Bullet>::type>::type;

int main() {
  auto& logger = debug::Logger::init();
  auto pool = core::ThreadPool::init();
  auto world = GameWorld::create();
  auto os_timer = core::FrameTimer::init();
  auto pacer = core::FramePacer::init();

  world.spawn<Player>(Position{0.0f, 0.0f}, Velocity{2.0f, -1.0f}, Health{255}, DebugMarker{});
  for (usize i = 0; i < 500000; ++i) {
    world.spawn<Enemy>(Position{static_cast<float>(i), 0.0f}, Velocity{1.0f, 1.0f}, Health{10});
    world.spawn<Bullet>(Position{-static_cast<float>(i), 0.0f}, Velocity{1.0f, 1.0f}, Damage{1});
  }

  logger.debug("Archetype count: ", world.get_archetype_count())
    .debug("Child thread count: ", pool.thread_count())
    .debug("Entity count: ", world.entity_registry().registered());

  std::atomic_bool frame_complete{false};
  for (usize frame = 0; frame < 500; ++frame) {
    float dt = pacer.begin_frame();
    frame_complete.store(false, mem_rel);

    pool.run([&world, &frame_complete, dt]() {
      ecs::Pipeline::run_par<PhysicsSystems>(world, dt);
      frame_complete.store(true, mem_rel);
      frame_complete.notify_one();
    });

    world.view<Position, DebugMarker>().each([dt, &logger, frame](ecs::Entity, ecs::Ref<Position> pos, ecs::Ref<DebugMarker>) {
      auto& [x, y, z] = pos;
      logger.info("Frame ", frame, " \t| dt: ", dt, "\t| Player Position {", x, ", ", y, "}");
    });

    frame_complete.wait(false, mem_acq);
    pacer.end_frame();
  }

  logger.success("Test succeeded!");
  return 0;
}
