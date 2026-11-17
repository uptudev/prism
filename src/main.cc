#include <atomic>
#include <iostream>
#include <string>

import core;
import ecs;

using namespace ecs::components;

// Archetype declarations
struct Player { using Signature = gen::TypeList<Position, Velocity, Health, DebugMarker>; };
struct Enemy { using Signature = gen::TypeList<Position, Velocity, Health>; };
struct Bullet { using Signature = gen::TypeList<Position, Velocity, Damage>; };

struct MovementSystem {
  using Signature = gen::TypeList<Position, Velocity>;

  static void update(Position &pos, Velocity &vel, float dt) {
    pos.x += vel.dx * dt;
    pos.y += vel.dy * dt;
    pos.z += vel.dz * dt;
  }
};

using PhysicsSystems = gen::TypeList<MovementSystem>;
using GameWorld = ecs::WorldFromList<ecs::ArchetypeBuilder<Player, Enemy, Bullet>::type>::type;

int main() {
  core::ScopedHighResTimer os_timer;
  core::FramePacer pacer(/*target_fps=*/300);

  auto pool = core::ThreadPool::init();
  auto world = GameWorld::create();

  world.spawn<Player>(Position{0.0f, 0.0f}, Velocity{2.0f, -1.0f}, Health{255}, DebugMarker{});
  for (usize i = 0; i < 5000; ++i) {
    world.spawn<Enemy>(Position{static_cast<float>(i), 0.0f}, Velocity{1.0f, 1.0f}, Health{10});
    world.spawn<Bullet>(Position{-static_cast<float>(i), 0.0f}, Velocity{1.0f, 1.0f}, Damage{1});
  }

  std::string out;
  out += "Archetype count: " + std::to_string(world.get_archetype_count()) + "\n";
  out += "Child thread count: " + std::to_string(pool.thread_count()) + "\n";
  out += "Entity count: " + std::to_string(world.entity_registry().registered()) + "\n";

  std::atomic_bool frame_complete{false};
  for (usize frame = 0; frame < 500; ++frame) {
    float dt = pacer.begin_frame();
    frame_complete.store(false, mem_rel);

    pool.run([&world, &frame_complete, dt]() {
      ecs::Pipeline::run_par<PhysicsSystems>(world, dt);
      frame_complete.store(true, mem_rel);
      frame_complete.notify_one();
    });

    world.view<Position, DebugMarker>().each([dt, &out, frame](ecs::Entity, Position& pos, DebugMarker&) {
      out += "Frame " + std::to_string(frame)
          + " \t| dt: " + std::to_string(dt)
          + "\t| Player Position {" + std::to_string(pos.x) + ", " + std::to_string(pos.y) + "}\n";
    });

    frame_complete.wait(false, mem_acq);
    pacer.end_frame();
  }

  std::cerr << out << std::endl;
  return 0;
}
