module;
#include "EASTL/slist.h"
#include <cstddef>

export module entities;
namespace {
  using usize = std::size_t;
} // namespace

export namespace ecs {
  /**
   * Entity
   * A bare abstraction over a simple lookup id.
   *
   * id: the underlying unsigned size_t id value
   */
  struct Entity {
    usize id;
    // implicitly unwraps to the inner type when passed as one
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
    usize get_next_id();
    usize index_ = 0;
    eastl::slist<std::size_t> freed_;
  public:
    Entity next();
    void free(const usize);
    usize registered() const {
      return index_ - freed_.size();
    };
  };

  Entity EntityRegistry::next() {
    return Entity(get_next_id());
  }

  void EntityRegistry::free(const usize id) {
    freed_.push_front(id);
  }

  usize EntityRegistry::get_next_id() {
    usize id;
    if (freed_.empty()) id = index_++;
    else {
      id = freed_.front();
      freed_.pop_front();
    }
    return id;
  }

} // namespace ecs
