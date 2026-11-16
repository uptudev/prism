#include <atomic>
#include <iostream>
#include <algorithm>
#include <ranges>
#include <thread>
#include "EASTL/tuple.h"
#if defined(_MSC_VER)
#include <intrin.h> // Required for _mm_pause on MSVC
#endif

import core;
import debug;
import ecs;

using ecs::components::Position;
using ecs::components::Velocity;
using ecs::components::Health;
using ecs::components::Damage;

struct Player {
  using Signature = gen::TypeList<Position, Velocity, Health>;
};
struct Enemy {
  using Signature = gen::TypeList<Position, Velocity, Health>;
};
struct Bullet {
  using Signature = gen::TypeList<Position, Velocity, Damage>;
};
using ArchLists = ecs::ArchetypeBuilder<Player, Enemy, Bullet>::type;
using GameWorld = ecs::WorldFromList<ArchLists>::type;
template <typename... Cs>
using TargetArchetype = ecs::Archetype<Cs...>;

int main() {
  debug::eprintln("Beginning ThreadPool test...");
  auto pool = core::ThreadPool::init();
  auto world = GameWorld::create();

  world.spawn<Player>(Position{0.0f, 0.0f}, Velocity{0.0f, 0.0f}, Health{255});

  // populate the archetypes a bit
  for (usize i = 0; i < 500; ++i) {
    world.spawn<Enemy>(Position{static_cast<float>(i), 0.0f}, Velocity{1.0f, 1.0f}, Health{10});
    world.spawn<Bullet>(Position{-static_cast<float>(i), 0.0f}, Velocity{1.0f, 1.0f}, Damage{1});
  }

  debug::eprint("Total Archetypes: ");
  debug::eprintln(world.get_archetype_count());
  debug::eprint("Total Entities: ");
  debug::eprintln(world.entity_registry().registered());

  constexpr usize kTestFrames = 5;
  for (usize frame = 0; frame < kTestFrames; ++frame) {
    std::atomic_bool frame_complete{false};

    pool.run([&world, &frame_complete]() {
      world.view<Position, Velocity>().par_each([](ecs::Entity entity, Position& pos, Velocity& vel) {
        pos.x += vel.dx;
        pos.y += vel.dy;
        pos.z += vel.dz;
      });

      world.view<Damage>().par_each([](ecs::Entity entity, Damage& dmg) {
        if (dmg.hp > 0) {
        }
      });
      frame_complete.store(true, mem_rel);
    });

    // wait for threadpool
    while (!frame_complete.load(mem_acq)) {
    #if defined(_MSC_VER)
      _mm_pause();
    #elif defined(__x86_64__) || defined(_M_X64)
      __asm__ __volatile__("pause" ::: "memory");
    #else
      std::this_thread::yield();
    #endif
    }
  }

  debug::eprintln("\n[+] PARALLEL THREADPOOL ECS TEST FINISHED SUCCESSFULLY ");
  return 0;
}
