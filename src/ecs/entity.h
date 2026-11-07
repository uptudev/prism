#ifndef DGE_SRC_ECS_ENTITY_H_
#define DGE_SRC_ECS_ENTITY_H_

#include <cstddef>
#include <limits>

#include <EASTL/slist.h>
#include <EASTL/optional.h>

namespace ecs {
/*
 * Entity 
 * A bare abstraction over a simple lookup id.
 *
 * id(): returns the underlying unsigned size_t id value
 */
class Entity {
public:
  explicit Entity(std::size_t id);
  std::size_t id() const { return id_; }

private:
  std::size_t id_;
};

/*
 * EntityRegistry
 * Ensures unique assignment of Entity ids, and reuses freed values.
 *
 * New(): generates a new Entity
 * Free(Entity e): frees a given entity
 */
class EntityRegistry {
public:
  EntityRegistry();
  Entity New();
  void Free(Entity e);

private:
  std::size_t IncrementIndex();
  std::size_t index_ = 0;
  // this is only optional to ensure a unique sentinel value (nullopt) exists to
  // discern the root of the linked list, as EASTL doesn't automatically return
  // an optional value
  eastl::slist<eastl::optional<std::size_t>> freed_;
};
}   // namespace ecs

#endif  // DGE_SRC_ECS_ENTITY_H_
