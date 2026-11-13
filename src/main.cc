#include <algorithm>
#include <ranges>

import entity;
import print;

int main() {
  auto entities = ecs::EntityRegistry::create();
  auto new_entity = [&entities](auto){ entities.next(); };

  std::ranges::for_each(std::views::iota(0, 3), new_entity);
  entities.free(ecs::Entity::from_id(0));
  entities.free(ecs::Entity::from_id(1));
  std::ranges::for_each(std::views::iota(0, 4), new_entity);

  debug::eprint(entities.next().get_id());
  return 0;
}
