module;
#include <cstdint>

module entities;
import aliases;

namespace ecs {

  Entity EntityRegistry::next(uint32_t archetype_index, uint32_t row) {
    ++alive_count_;
    // Reuse a freed slot if available before growing `locations_`
    if (free_head_ != UINT32_MAX) [[likely]] {
      uint32_t id = free_head_;
      free_head_ = locations_[id].row; // Pop next free slot from chain
      locations_[id] = EntityLocation{archetype_index, row};
      return Entity{id};
    }

    usize id = next_id_++;
    locations_.push_back(EntityLocation{archetype_index, row});
    return Entity{id};
  }

  const EntityLocation* EntityRegistry::get_location(
    Entity e
  ) const noexcept {
    if (e.id >= next_id_) [[unlikely]] return nullptr;
    const auto& loc = locations_[e.id];
    if (loc.archetype_index == UINT32_MAX) [[unlikely]] return nullptr;
    return &loc;
  }

  void EntityRegistry::update_row(Entity e, uint32_t new_row) noexcept {
    if (
      e.id < next_id_ &&
      locations_[e.id].archetype_index != UINT32_MAX
    ) [[likely]] {
      locations_[e.id].row = new_row;
    }
  }

  bool EntityRegistry::free(Entity e) noexcept {
    if (
      e.id >= next_id_ ||
      locations_[e.id].archetype_index == UINT32_MAX
    ) [[unlikely]] {
      return false;
    }
    --alive_count_;
    // Embed previous `free_head_` inside `row` for zero-overhead free list
    locations_[e.id] = EntityLocation{UINT32_MAX, free_head_};
    free_head_ = static_cast<uint32_t>(e.id);
    return true;
  }

} // namespace ecs
