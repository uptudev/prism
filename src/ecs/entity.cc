#include "ecs/entity.h"

namespace ecs {
Entity::Entity(std::size_t id) : id_(id) {}
EntityRegistry::EntityRegistry() { freed_.push_front(eastl::nullopt); }

Entity EntityRegistry::New() {
  auto id = freed_.front();
  if (id) {
    freed_.pop_front();
  } else {
    id = RegisterNext();
  }
  return Entity(*id);
}

void EntityRegistry::Free(Entity e) {
  freed_.push_front(e.GetId());
}

std::size_t EntityRegistry::RegisterNext() {
  std::size_t id = index_;
  index_++;
  return id;
}
} // namespace ecs
