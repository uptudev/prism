#include "ecs/entity.h"

namespace ecs {
  Entity::Entity(std::size_t id) : id_(id) {}

  EntityRegistry::EntityRegistry() { freed_.push_front(0); }

  Entity EntityRegistry::New() {
    std::size_t id = freed_.front();
    if (id == 0) {
      id = RegisterNext();
    } else {
      freed_.pop_front();
    }
    return Entity(id);
  }

  void EntityRegistry::Free(Entity e) {
    freed_.push_front(e.GetId());
  }

  std::size_t EntityRegistry::RegisterNext() {
    std::size_t id = index_;
    index_++;
    return id;
  }
}
