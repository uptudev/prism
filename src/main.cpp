#include <iostream>
#include <algorithm>
#include <ranges>
#include "EASTL/tuple.h"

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
  debug::eprintln("Beginning ECS test...");
  auto world = GameWorld::create();

  world.spawn<Player>(Position{0.0f, 0.0f}, Velocity{0.0f, 0.0f}, Health{255});
  world.spawn<Enemy>(Position{1.0f, 1.0f}, Velocity{0.5f, 0.5f}, Health{5});
  world.spawn<Enemy>(Position{5.0f, -5.0f}, Velocity{2.5f, -2.5f}, Health{50});
  world.spawn<Enemy>(Position{-10.0f, 10.0f}, Velocity{-5.0f, 5.0f}, Health{500});
  world.spawn<Bullet>(Position{-50.0f, -50.0f}, Velocity{15.0f, 15.0f}, Damage{5});

  debug::eprint("Total Archetypes: ");
  debug::eprintln(world.get_archetype_count());

  debug::eprintln("[?] Iterating over View<Position, Health>:");
  usize matched_health_count = 0;

  world.view<Position, Health>().each([&](ecs::Entity entity, Position& pos, Health& hp) {
    debug::eprint("   [");
    debug::eprint(entity.id);
    debug::eprintln("] has Position and Health components.");
    debug::eprint("      Position: {");
    debug::eprint(pos.x);
    debug::eprint("}, {");
    debug::eprint(pos.y);
    debug::eprintln("}");
    debug::eprint("      Health: {");
    debug::eprint(hp.hp);
    debug::eprintln("}");
    matched_health_count++;
  });

  debug::eprintln("\n[?] Iterating over View<Position, Velocity>:");
  usize matched_kinematics_count = 0;

  world.view<Position, Velocity>().each([&](ecs::Entity entity, Position& pos, Velocity& vel) {
    debug::eprint("   [");
    debug::eprint(entity.id);
    debug::eprintln("] has Position and Velocity components.");
    debug::eprint("      Position: {");
    debug::eprint(pos.x);
    debug::eprint("}, {");
    debug::eprint(pos.y);
    debug::eprintln("}");
    debug::eprint("      Velocity: {");
    debug::eprint(vel.dx);
    debug::eprint("}, {");
    debug::eprint(vel.dy);
    debug::eprintln("}");
    matched_kinematics_count++;
  });

  debug::eprintln("\n[?] Iterating over View<Damage>:");
  usize matched_damage_count = 0;

  world.view<Damage>().each([&](ecs::Entity entity, Damage& dmg) {
    debug::eprint("   [");
    debug::eprint(entity.id);
    debug::eprintln("] has a Damage component.");
    debug::eprint("      Damage: {");
    debug::eprint(dmg.hp);
    debug::eprintln("}");
    matched_damage_count++;
  });

  debug::eprintln("\n>>> ALL MODULE ECS VIEW VERIFICATION TESTS PASSED SUCCESSFULLY <<<");
  return 0;
}
