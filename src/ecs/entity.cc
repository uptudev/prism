module;
#include <cstddef>
#include <limits>
#include <EASTL/slist.h>
#include <EASTL/optional.h>

export module entity;

namespace ecs {
/*
 * Entity 
 * A bare abstraction over a simple lookup id.
 *
 * from_id(): creates an Entity from a raw ID value
 * get_id(): returns the underlying unsigned size_t id value
 */
export class Entity {
public:
  static constexpr Entity from_id(const std::size_t id) { return Entity(id); };
  std::size_t get_id() const { return id_; };

private:
  constexpr explicit Entity(const std::size_t id) : id_(id) {};
  std::size_t id_;
};

/*
 * EntityRegistry
 * Ensures unique assignment of Entity ids, and reuses freed values.
 *
 * New(): generates a new Entity
 * Free(Entity e): frees a given entity
 */
export class EntityRegistry {
public:
  static constexpr EntityRegistry create() { return EntityRegistry(); };
  Entity next() { return Entity::from_id(index_++); };
  void free(const Entity& e) {
    if (e.get_id() > index_) return; // invalid ID
    if (index_ > 0) index_--;
  };

private:
  std::size_t index_ = 0;
};

} // namespace ecs
