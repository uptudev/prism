module;
#include "EASTL/vector.h"
#include <cstddef>
#include <cstdint>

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
    usize id = static_cast<usize>(-1);
    constexpr operator usize() const { return id; }
    constexpr bool is_valid() const { return id != static_cast<usize>(-1); }
  };

  struct EntityLocation {
    uint32_t archetype_index = UINT32_MAX;
    uint32_t row = UINT32_MAX;
  };

  /**
   * EntityRegistry
   * Ensures unique assignment of Entity ids, and reuses freed values.
   *
   * next(): generates a new Entity
   * free(const usize): frees a given entity
   */
  struct EntityRegistry {
    usize next_id_ = 0;
    usize alive_count_ = 0;
    uint32_t free_head_ = UINT32_MAX;
    eastl::vector<EntityLocation> locations_;

  public:
    Entity next(uint32_t archetype_index, uint32_t row);
    const EntityLocation* get_location(Entity e) const;
    void update_row(Entity e, uint32_t new_row);
    bool free(Entity e);
    usize registered() const { return alive_count_; }
  };
} // namespace ecs
