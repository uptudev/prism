module;
#include <EASTL/slist.h>

module entities;
import aliases;

namespace ecs {
  Entity EntityRegistry::next() { return Entity(get_next_id()); }
  void EntityRegistry::free(const usize id) { freed_.push_front(id); }
  usize EntityRegistry::get_next_id() {
    if (freed_.empty()) return index_++;
    usize id = freed_.front();
    freed_.pop_front();
    return id;
  }
} // namespace ecs
