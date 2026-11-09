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
 * from_id(): creates an Entity from a raw ID value
 * get_id(): returns the underlying unsigned size_t id value
 */
class Entity {
public:
  static constexpr Entity from_id(std::size_t id) { return Entity(id); }
  std::size_t get_id() const;

private:
  constexpr explicit Entity(std::size_t id) : id_(id) {};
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
  static constexpr EntityRegistry create() { return EntityRegistry(); }
  Entity next();
  void free(Entity e);

private:
  std::size_t index_ = 0;
};
}   // namespace ecs

#endif  // DGE_SRC_ECS_ENTITY_H_
