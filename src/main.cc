#include <algorithm>
#include <ranges>

import core;
import debug;
import ecs;

int main() {
  auto entities = ecs::EntityRegistry::create();
  auto new_entity = [&entities](auto){ debug::eprintln(entities.next().get_id()); };

  std::ranges::for_each(std::views::iota(0, 3), new_entity);
  entities.free(ecs::Entity::from_id(0));
  entities.free(ecs::Entity::from_id(1));
  std::ranges::for_each(std::views::iota(0, 4), new_entity);
}
