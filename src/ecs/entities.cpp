module;
#include "EASTL/slist.h"
#include <cstddef>

export module entities;
import aliases;

export namespace ecs {
  /**
   * Entity
   * A bare abstraction over a simple lookup id.
   *
   * id: the underlying unsigned size_t id value
   */
  struct Entity {
    usize id;
    operator usize() const { return id; }
  };

  /**
   * EntityRegistry
   * Ensures unique assignment of Entity ids, and reuses freed values.
   *
   * next(): generates a new Entity
   * free(const usize): frees a given entity
   */
  struct EntityRegistry {
    usize index_ = 0;
    eastl::slist<std::size_t> freed_;
    usize get_next_id();

  public:
    Entity next();
    void free(const usize);
    usize registered() const { return index_ - freed_.size(); };
  };
} // namespace ecs
