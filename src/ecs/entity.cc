#include "ecs/entity.h"

namespace ecs {
/* Constructors */
Entity::Entity(std::size_t id) : id_(id) {}
EntityRegistry::EntityRegistry() { freed_.push_front(eastl::nullopt); }

/*
 * EntityRegistry::New()
 * Registers a new Entity with a unique identifier
 */
Entity EntityRegistry::New() {
  auto id = freed_.front();
  if (id) {
    freed_.pop_front();
  } else {
    id = IncrementIndex();
  }
  return Entity(*id);
}

/*
 * EntityRegistry::Free(Entity e)
 * Frees a registered Entity identifier
 */
void EntityRegistry::Free(Entity e) {
  if (e.id() > index_) return;
  freed_.push_front(e.id());
}

/*
 * EntityRegistry::IncrementIndex()
 * Increments the internal index (end of the registry) and returns the old value
 */
std::size_t EntityRegistry::IncrementIndex() {
  std::size_t id = index_;
  index_++;
  return id;
}
} // namespace ecs
