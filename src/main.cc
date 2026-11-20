#include <atomic>
#include <chrono>
#include <tuple>

import core;
import debug;
import ecs;

using namespace ecs;
using namespace ecs::components;
using namespace gen;

using GameWorld = WorldFromList<ArchetypeBuilder<Player, Enemy, Bullet>::type>::type;

int main() {
  auto& logger = debug::Logger::init();
  auto pool = core::ThreadPool::init();
  auto world = GameWorld::create();
  auto os_timer = core::FrameTimer::init();
  auto pacer = core::FramePacer::init();

  // seed 1 player + 1M enemies/bullets; stagger bullet x-positions so ~5k recycle per frame
  world.spawn<Player>(Position{0.0f, 0.0f}, Velocity{2.0f, -1.0f}, Health{255}, DebugMarker{});
  for (usize i = 0; i < 500000; ++i) {
    world.spawn<Enemy>(Position{static_cast<float>(i), 0.0f}, Velocity{1.0f, 1.0f}, Health{10});
    world.spawn<Bullet>(Position{static_cast<float>(i % 500) * 0.00333f, 0.0f}, Velocity{1.0f, 1.0f}, Damage{1});
  }

  double total_flush_sec = 0.0;
  usize initial_count = world.entity_registry().registered();
  logger.debug("Archetype count: ", world.get_archetype_count())
    .debug("Child thread count: ", pool.thread_count())
    .debug("Entity count: ", initial_count);

  std::atomic_bool frame_complete{false};
  for (usize frame = 0; frame < 500; ++frame) {
    float dt = pacer.begin_frame();
    frame_complete.store(false, mem_rel);

    // dispatch onto a worker so `tls_local_queue` and `tls_worker_index` are valid during `run_par`
    pool.run([&world, &frame_complete, dt]() {
      /* Parallelized code goes here */
      Pipeline::run_par<systems::PhysicsSystems>(world, dt);
      frame_complete.store(true, mem_rel);
      frame_complete.notify_one();
    });
    frame_complete.wait(false, mem_acq);

    /* Sync code goes here */
    world.view<Position, DebugMarker>().each([dt, &logger, frame](ecs::Entity, ecs::Ref<Position> pos, ecs::Ref<DebugMarker>) {
      auto& [x, y, z] = pos;
      logger.info("Frame ", frame, " \t| dt: ", dt, "\t| Player Position {", x, ", ", y, "}");
    });

    // replay deferred destroys and spawns on the main thread after all workers finish
    auto flush_start = core::FramePacer::Clock::now();
    world.flush();
    auto flush_end = core::FramePacer::Clock::now();
    total_flush_sec += std::chrono::duration<double>(flush_end - flush_start).count();

    pacer.end_frame();
  }

  usize destroyed_count = initial_count - world.entity_registry().registered();
  logger.info("Destroyed ", destroyed_count, " entities across 500 frames")
    .info("Avg flush() time: ", (total_flush_sec / 500.0) * 1000.0, " ms/frame")
    .info("Remaining entities: ", world.entity_registry().registered());

  logger.success("Test succeeded!");
  return 0;
}
