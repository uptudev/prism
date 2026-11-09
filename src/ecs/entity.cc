#include "ecs/entity.h"

namespace ecs {

std::size_t Entity::get_id() const { return id_; }

/*
 * EntityRegistry::next()
 * Generates a new Entity with a unique identifier
 */
Entity EntityRegistry::next() { return Entity::from_id(index_++); }

/*
 * EntityRegistry::free(Entity e)
 * Frees a registered Entity identifier for reuse
 * world.free(Entity) should also invoke a swap-&-pop on other registries; as such, 
 * after swapping the newest entity with the freed entity in all registries, the 
 * EntityRegistry will reuse the last number via a simple decrement
 */
void EntityRegistry::free(Entity e) {
  if (e.get_id() > index_) return; // invalid ID
  if (index_ > 0) index_--;
}

} // namespace ecs
