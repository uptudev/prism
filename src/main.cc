#include <atomic>
#include <chrono>
#include <EASTL/tuple.h>

import core;
import debug;
import ecs;

using namespace ecs;
using namespace ecs::components;
using namespace gen;

using GameWorld = WorldFromList<ArchetypeBuilder<Player, Enemy, Bullet>::type>::type;

static_assert(
  sizeof(Archetype<Position, Velocity, Health, DebugMarker>) ==
  sizeof(Archetype<Position, Velocity, Health>),
  "0-field tag components must occupy zero bytes in Archetype"
);

int main() {
  auto game = core::Game<GameWorld>::create()
    .with_par(Pipeline::run_par<systems::PhysicsSystems>);
  auto& logger = debug::Logger::init();

  // seed 1 player + 1M enemies/bullets; stagger bullet x-positions so ~5k recycle per frame
  auto _player = game.world().spawn<Player>(Position{0.0f, 0.0f}, Velocity{2.0f, -1.0f}, Health{255}, DebugMarker{});
  for (usize i = 0; i < 500000; ++i) {
    auto _enemy = game.world().spawn<Enemy>(Position{static_cast<float>(i), 0.0f}, Velocity{1.0f, 1.0f}, Health{10});
    auto _bullet = game.world().spawn<Bullet>(Position{static_cast<float>(i % 500) * 0.00333f, 0.0f}, Velocity{1.0f, 1.0f}, Damage{1});
  }

  usize initial_count = game.world().entity_registry().registered();
  logger.debug("Archetype count: {}", game.world().get_archetype_count())
    .debug("Child thread count: {}", game.thread_count())
    .debug("Entity count: {}", initial_count);
  logger.flush();

  float total_work_ms = 0.0f;
  float max_work_ms = 0.0f;

  constexpr usize kFrameLimit = 500;

  for (usize frame = 0; frame != kFrameLimit; ++frame) {
    game.step();

    // add frame stats to summmarize after runtime
    auto s = game.stats();
    total_work_ms += s.work_ms;
    if (s.work_ms > max_work_ms) max_work_ms = s.work_ms;
  }

  logger.debug("Destroyed {} entities across 500 frames", game.world().deleted_)
    .debug("Spawned {} entities across 500 frames", game.world().spawned_)
    .debug("Remaining entities: {}", game.world().entity_registry().registered());

  const float avg_work_time = total_work_ms / static_cast<float>(kFrameLimit);
  logger.success("Test succeeded!")
    .debug("Average work frametime: {:.5f} ms", avg_work_time)
    .debug("Average framerate: {:.2f} FPS", 1000.0f / avg_work_time)
    .debug("Peak work frametime: {:.5f} ms", max_work_ms)
    .debug("Lowest framerate: {:.2f} FPS", 1000.0f / max_work_ms);
  return 0;
}
