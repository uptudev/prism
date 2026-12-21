#include <EASTL/tuple.h>
#include <chrono>
#include <random>
#include <thread>
#include <tracy/Tracy.hpp>

import core;
import debug;
import ecs;

using namespace ecs;
using namespace ecs::components;
using namespace gen;

using GameWorld = WorldFromList<ArchetypeBuilder<Player, Enemy, Bullet>::type>::type;

int main() {
  auto& logger = debug::Logger::init();
#ifdef TRACY_ENABLE
  tracy::SetThreadName("Main Thread");
  logger.debug("Waiting for tracy to connect on localhost:8086...").flush();
  while (!TracyIsConnected) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
#endif

  static SpatialGrid grid{2.0f};
  auto game = core::Game<GameWorld>::create()
    .with_par([](GameWorld& w, float dt) {
      Pipeline::run_par<systems::PrePhysicsSystems>(w, dt);
      grid.rebuild_and_query<systems::CollisionRules>(w);
      CollisionPipeline::accumulate<systems::CollisionRules>(w);
    });

  std::mt19937 rng{42u};
  std::uniform_real_distribution<float> pos_xy{0.0f, 200.0f};
  std::uniform_real_distribution<float> pos_z{0.0f, 100.0f};
  std::uniform_real_distribution<float> vel_dist{-15.0f, 15.0f};

  // seed 1 player + 1M randomly dispersed enemies/bullets with random velocities
  auto _player = game.world().spawn<Player>(
    Position{100.0f, 100.0f, 50.0f},
    Velocity{2.0f, -1.0f, 0.0f},
    Health{255},
    BoundingSphere{0.5f},
    DamageAccum{0}
  );

  for (usize i = 0; i < 125000; ++i) {
    auto _enemy = game.world().spawn<Enemy>(
      Position{pos_xy(rng), pos_xy(rng), pos_z(rng)},
      Velocity{vel_dist(rng), vel_dist(rng), vel_dist(rng)},
      Health{10},
      BoundingSphere{0.5f},
      DamageAccum{0}
    );
    auto _bullet = game.world().spawn<Bullet>(
      Position{pos_xy(rng), pos_xy(rng), pos_z(rng)},
      Velocity{vel_dist(rng), vel_dist(rng), vel_dist(rng)}, Damage{1},
      BoundingSphere{0.1f},
      NoAccum {}
    );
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

  logger.debug("Destroyed {} entities across {} frames", game.world().deleted_, kFrameLimit)
    .debug("Spawned {} entities across {} frames", game.world().spawned_, kFrameLimit)
    .debug("Remaining entities: {}", game.world().entity_registry().registered());

  const float avg_work_time = total_work_ms / static_cast<float>(kFrameLimit);
  logger.success("Test succeeded!")
    .debug("Average work frametime: {:.5f} ms", avg_work_time)
    .debug("Average framerate: {:.2f} FPS", 1000.0f / avg_work_time)
    .debug("Peak work frametime: {:.5f} ms", max_work_ms)
    .debug("Lowest framerate: {:.2f} FPS", 1000.0f / max_work_ms);
  const auto& gs = grid.timing_stats();
  if (gs.frames > 0) {
    logger.debug("Avg grid build: {:.5f} ms | Avg grid query: {:.5f} ms",
                gs.build_ms / static_cast<double>(gs.frames),
                gs.query_ms / static_cast<double>(gs.frames));
  }

  return 0;
}
