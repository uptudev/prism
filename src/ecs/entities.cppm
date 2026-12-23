module;
#include <cstddef>
#include <cstdint>

#include <EASTL/vector.h>

/**
 * Entity handles, archetype row locations, and intrusive free-list ID
 * allocation.
 */
export module entities;
import aliases;

export namespace ecs {

  /// Lightweight numeric handle identifying an entity (`SIZE_MAX` = invalid).
  struct Entity {
    usize id = static_cast<usize>(-1);

    [[nodiscard]] constexpr operator usize() const noexcept { return id; }

    [[nodiscard]] constexpr bool is_valid() const noexcept {
      return id != static_cast<usize>(-1);
    }
  };

  /**
   * Maps an entity ID to its owning archetype table index and dense row offset.
   * When freed, `archetype_index == UINT32_MAX` and `row` points to the next ID.
   */
  struct EntityLocation {
    uint32_t archetype_index = UINT32_MAX;
    uint32_t row = UINT32_MAX;
  };

  /**
   * Allocates entity IDs and tracks their live `(archetype_index, row)`
   * locations, recycling freed slots via an O(1) intrusive free list embedded
   * in `locations_`.
   */
  class EntityRegistry {
  public:
    /// Allocates or recycles an `Entity` ID and records its initial location.
    [[nodiscard]] Entity next(uint32_t archetype_index, uint32_t row);

    /// Returns a pointer to `e`'s location, or `nullptr` if invalid/freed.
    [[nodiscard]] const EntityLocation* get_location(Entity e) const noexcept;

    /// Updates `e`'s row offset in place (used after swap-and-pop compaction).
    void update_row(Entity e, uint32_t new_row) noexcept;

    /// Marks `e` as dead and pushes its slot onto the intrusive free list.
    bool free(Entity e) noexcept;

    /// Returns the number of currently alive entities.
    [[nodiscard]] usize registered() const noexcept { return alive_count_; }

  private:
    usize next_id_ = 0;
    usize alive_count_ = 0;
    uint32_t free_head_ = UINT32_MAX;
    eastl::vector<EntityLocation> locations_;
  };

} // export namespace ecs
