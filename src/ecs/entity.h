#ifndef DGE_SRC_ECS_ENTITY_H_
#define DGE_SRC_ECS_ENTITY_H_

#include <cstddef>
#include <limits>

#include <EASTL/slist.h>
#include <EASTL/optional.h>

namespace ecs {
// Entity is a bare abstraction over a simple lookup id.
class Entity {
public:
  explicit Entity(std::size_t id);
  std::size_t GetId() const { return id_; }

private:
  std::size_t id_;
};

class EntityRegistry {
public:
  EntityRegistry();
  Entity New();
  void Free(Entity e);

private:
  std::size_t RegisterNext();
  std::size_t index_ = 0;
  eastl::slist<eastl::optional<std::size_t>> freed_;
};
}   // namespace ecs

#endif  // DGE_SRC_ECS_ENTITY_H_
