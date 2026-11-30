module;
#include <cstdint>
module entities;
import aliases;

namespace ecs {
  Entity EntityRegistry::next(uint32_t archetype_index, uint32_t row) {
    ++alive_count_;
    // reuse a freed slot if available before growing `locations_`
    if (free_head_ != UINT32_MAX) [[likely]] {
      uint32_t id = free_head_;
      free_head_ = locations_[id].row; // pop next free slot from intrusive chain
      locations_[id] = EntityLocation{archetype_index, row};
      return Entity{id};
    }

    usize id = next_id_++;
    locations_.push_back(EntityLocation{archetype_index, row});
    return Entity{id};
  }

  const EntityLocation* EntityRegistry::get_location(Entity e) const {
    if (e.id >= next_id_) [[unlikely]] return nullptr;
    const auto& loc = locations_[e.id];
    if (loc.archetype_index == UINT32_MAX) [[unlikely]] return nullptr;
    return &loc;
  }

  void EntityRegistry::update_row(Entity e, uint32_t new_row) {
    if (e.id < next_id_ && locations_[e.id].archetype_index != UINT32_MAX) [[likely]] {
      locations_[e.id].row = new_row;
    }
  }

  bool EntityRegistry::free(Entity e) {
    if (e.id >= next_id_ || locations_[e.id].archetype_index == UINT32_MAX) [[unlikely]] return false;
    --alive_count_;
    // embed the previous `free_head_` inside `row` so freed slots need zero extra storage
    locations_[e.id] = EntityLocation{UINT32_MAX, free_head_};
    free_head_ = static_cast<uint32_t>(e.id);
    return true;
  }

} // namespace ecs
