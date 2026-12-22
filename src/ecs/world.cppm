module;
#include "EASTL/array.h"
#include "EASTL/tuple.h"
#include "EASTL/vector.h"
#include "EASTL/utility.h"
#include <tracy/Tracy.hpp>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <type_traits>
#include <utility>

/**
 * Archetype-backed ECS World owning entity tables, registry, back-references, and command buckets.
 */
export module world;
import aliases;
import archetypes;
import entities;
import generics;
import thread_pool;
import rng;
export import commands;
export import events;
export import view;

export namespace ecs {

inline a_usize g_next_resource_id{0};

template <typename T>
usize resource_slot_index() noexcept {
  static const usize idx = g_next_resource_id.fetch_add(1, mem_rlx);
  return idx;
}

template <typename... Archetypes>
class World;

/** Instantiates a `World<Archetypes...>` from a `gen::List` of component signature lists. */
template <typename ArchetypeList>
struct WorldFromList;

template <typename... Archetypes>
struct WorldFromList<gen::List<Archetypes...>> {
  using type = World<typename ListToArchetype<Archetypes>::type...>;
};

/**
 * Owns all compile-time `Archetypes...`, the `EntityRegistry`, eager `BackRefTable`,
 * and per-worker deferred command buckets.
 */
template <typename... Archetypes>
class World {
public:
  template <typename WorldType, typename... QueryParams>
  friend class View;

  World() noexcept;
  [[nodiscard]] static World create() noexcept { return World(); }

  World(World&& other) noexcept;
  World& operator=(World&& other) noexcept;

  World(const World&) = delete;
  World& operator=(const World&) = delete;

  ~World() {
    for (auto& slot : resources_) {
      if (slot.ptr) slot.destroy(slot.ptr);
    }
  }


  /** Immediately spawns an entity into the archetype matching `EntityType::Components`. */
  template <typename EntityType, typename... Cs>
  [[nodiscard]] Entity spawn(Cs&&... components);

  /** Immediately invalidates incoming `EntityRef`s, destroys `e` via swap-and-pop, and recycles its ID. */
  bool destroy(Entity e);

  /** Registers `owner`'s `EntityRef` field `MemberPtr` so it is cleared when `target` is destroyed. */
  template <auto MemberPtr>
  void bind_ref(Entity owner, Entity target);

  /** Replays all queued worker spawn buckets on the calling thread and clears them. */
  void flush_spawn();

  /** Applies all queued worker destroy buckets on the calling thread and clears them. */
  void flush_destroy();

  /** Applies all queued worker `bind_ref` buckets on the calling thread and clears them. */
  void flush_bind_refs();

  /** Swaps all registered `EventQueue<T>` double-buffers for the next frame */
  void flush_events();

  /** Flushes pending deferred destroys, spawns, reference bindings, and events in order. */
  void flush() {
    flush_destroy();
    flush_spawn();
    flush_bind_refs();
    flush_events();
  }

  /** Returns a `Commands` buffer targeting the calling thread's deferred buckets. */
  [[nodiscard]] Commands commands() noexcept {
    return Commands {
      EventWriter<SpawnEvent>{&spawn_events_.local_buffer()},
      EventWriter<DestroyEvent>{&destroy_events_.local_buffer()},
      EventWriter<BindRefEvent>{&bind_ref_events_.local_buffer()},
      &table_
    };
  }

  /** Returns a query view over every archetype containing all of `QueryCs...`. */
  template <typename... QueryParams>
  [[nodiscard]] auto view() { return View<World<Archetypes...>, QueryParams...>(*this); }

  using ArchetypeTuple = eastl::tuple<Archetypes...>;

  /** Returns a pointer to a given Archetype within the world. */
  template <typename Archetype>
  [[nodiscard]] Archetype& get_archetype() noexcept { return eastl::get<Archetype>(archetypes_); }

  /** Returns the tuple of all archetype storages. */
  [[nodiscard]] ArchetypeTuple& archetypes() noexcept { return archetypes_; }
  [[nodiscard]] const ArchetypeTuple& archetypes() const noexcept { return archetypes_; }

  /** Returns the number of active worker threads/buckets. */
  [[nodiscard]] usize worker_count() const noexcept { return worker_count_; }


  /** Gets a collision bucket by the current worker index */
  [[nodiscard]] CollisionBucket& collision_bucket() noexcept {
    const usize idx = core::tls_local_queue ? (core::tls_worker_index + 1) : 0;
    assert(idx <= worker_count_);
    return buckets_[idx].collisions;
  }

  /**
  * Runs a function (usually a closure) over all of the buckets.
  * This is used to reduce collision events to a parallelizeable format.
  */
  template <typename Fn>
  void for_each_collision_bucket(Fn &&fn) {
    for (usize i = 0; i < worker_count_; ++i) fn(buckets_[i].collisions);
  }

  constexpr EntityRegistry& entity_registry() noexcept { return ent_registry_; }
  constexpr usize get_archetype_count() const noexcept { return sizeof...(Archetypes); }

  /** Inserts or replaces singleton resource `T` on the world in O(1). */
  template <typename T, typename... Args>
  T& insert_resource(Args&&... args) {
    using RawT = std::remove_cvref_t<T>;
    const usize idx = resource_slot_index<RawT>();
    if (idx >= resources_.size()) [[unlikely]] {
      resources_.resize(idx + 1);
    }
    ResourceSlot& slot = resources_[idx];
    if (slot.ptr) slot.destroy(slot.ptr);
    slot.ptr = new RawT(std::forward<Args>(args)...);
    slot.destroy = +[](void* p) { delete static_cast<RawT*>(p); };
    return *static_cast<RawT*>(slot.ptr);
  }

  /** Returns true if singleton resource `T` exists on the world. */
  template <typename T>
  [[nodiscard]] bool has_resource() const noexcept {
    const usize idx = resource_slot_index<std::remove_cvref_t<T>>();
    return idx < resources_.size() && resources_[idx].ptr != nullptr;
  }

  /** Fetches singleton resource `T&` in O(1) (default-constructing it on first access if `T` is default-constructible). */
  template <typename T>
  [[nodiscard]] T& resource();

  /** Fetches the RNG pool */
  [[nodiscard]] core::Rng& rng() { return resource<core::WorkerRngPool>().local(); }

  /** Fetches or initializes the double-buffered `EventQueue<T>` and registers it for frame-boundary swapping */
  template <typename T>
  [[nodiscard]] EventQueue<T>& event_queue() {
    using QueueT = EventQueue<std::remove_cvref_t<T>>;  // no ur a QueueT
    const usize idx = resource_slot_index<QueueT>();
    if (idx < resources_.size() && resources_[idx].ptr != nullptr) [[likely]] {
      return *static_cast<QueueT*>(resources_[idx].ptr);
    }
    std::scoped_lock lock(resource_mutex_);
    if (idx < resources_.size() && resources_[idx].ptr != nullptr) {
      return *static_cast<QueueT*>(resources_[idx].ptr);
    }
    QueueT& q = insert_resource<QueueT>(worker_count_);
    event_flushers_.push_back(EventFlusher{&q, +[](void* p) {
      static_cast<QueueT*>(p)->swap_buffers();
    }});
    return q;
  }

  usize deleted_{0};
  usize spawned_{0};

private:
  struct WorkerBuckets {
    CollisionBucket collisions;
  };

  struct ResourceSlot {
    void* ptr = nullptr;
    void (*destroy)(void*) = nullptr;
  };

  template <typename TargetSig>
  static consteval usize index_of() noexcept {
    usize found = sizeof...(Archetypes);
    usize idx = 0;
    (void)((std::is_same_v<typename Archetypes::Components, TargetSig> ? (found = idx, true) : (++idx, false)) || ...);
    return found;
  }

  void sync_table() noexcept;

  static void* find_component_storage(
    const WorldTable& table,
    uint32_t arch_idx,
    uint64_t comp_type_id
  ) noexcept;

  using DestroyFn = Entity(*)(void* arch, uint32_t row);

  static constexpr eastl::array<DestroyFn, sizeof...(Archetypes)> kDestroyTable{
    +[](void* raw, uint32_t row) -> Entity {
      return static_cast<Archetypes*>(raw)->swap_and_pop(row);
    }...
  };

  static constexpr eastl::array<uint64_t, sizeof...(Archetypes)> kSigHashes{
    type_id<typename Archetypes::Components>()...
  };

  struct PendingDestroy {
    uint32_t arch_idx;
    uint32_t row;
    Entity entity;
  };

  struct EventFlusher {
    void* queue;
    void (*swap)(void*);
  };

  eastl::tuple<Archetypes...> archetypes_;
  EntityRegistry ent_registry_;
  BackRefTable<WorldTable> back_refs_;
  eastl::array<void*, sizeof...(Archetypes)> arch_ptrs_{};
  WorldTable table_{};
  usize worker_count_ = 0;
  std::unique_ptr<WorkerBuckets[]> buckets_;
  eastl::vector<PendingDestroy> destroy_buffer_;
  eastl::vector<ResourceSlot> resources_;
  eastl::vector<EventFlusher> event_flushers_;
  EventQueue<SpawnEvent> spawn_events_;
  EventQueue<DestroyEvent> destroy_events_;
  EventQueue<BindRefEvent> bind_ref_events_;
  mutable std::mutex resource_mutex_;
};

// --- World Implementation ---

template <typename... Archetypes>
World<Archetypes...>::World() noexcept
  : worker_count_(core::ThreadPool::init().thread_count() > 0 ? core::ThreadPool::init().thread_count() : 1),
    buckets_(std::make_unique<WorkerBuckets[]>(worker_count_ + 1)),
    spawn_events_(worker_count_),
    destroy_events_(worker_count_),
    bind_ref_events_(worker_count_) {
  sync_table();
}

template <typename... Archetypes>
World<Archetypes...>::World(World&& other) noexcept
: archetypes_(std::move(other.archetypes_)),
  ent_registry_(std::move(other.ent_registry_)),
  back_refs_(std::move(other.back_refs_)),
  worker_count_(other.worker_count_),
  buckets_(std::move(other.buckets_)),
  resources_(std::move(other.resources_)),
  event_flushers_(std::move(other.event_flushers_)),
  spawn_events_(std::move(other.spawn_events_)),
  destroy_events_(std::move(other.destroy_events_)),
  bind_ref_events_(std::move(other.bind_ref_events_)) {
  other.worker_count_ = 0;
  other.resources_.clear();
  sync_table();
}

template <typename... Archetypes>
World<Archetypes...>& World<Archetypes...>::operator=(World&& other) noexcept {
  if (this != &other) {
    archetypes_ = std::move(other.archetypes_);
    ent_registry_ = std::move(other.ent_registry_);
    back_refs_ = std::move(other.back_refs_);
    worker_count_ = other.worker_count_;
    buckets_ = std::move(other.buckets_);
    for (auto& slot : resources_) {
      if (slot.ptr) slot.destroy(slot.ptr);
    }
    resources_ = std::move(other.resources_);
    event_flushers_ = std::move(other.event_flushers_);
    spawn_events_ = std::move(other.spawn_events_);
    destroy_events_ = std::move(other.destroy_events_);
    bind_ref_events_ = std::move(other.bind_ref_events_);
    other.worker_count_ = 0;
    other.resources_.clear();
    sync_table();
  }
  return *this;
}

template <typename... Archetypes>
template <typename T>
T& World<Archetypes...>::resource() {
  using RawT = std::remove_cvref_t<T>;
  const usize idx = resource_slot_index<RawT>();
  if (idx >= resources_.size()) [[unlikely]] {
    resources_.resize(idx + 1);
  }
  ResourceSlot& slot = resources_[idx];
  if (!slot.ptr) [[unlikely]] {
    if constexpr (std::is_default_constructible_v<RawT>) {
      slot.ptr = new RawT();
      slot.destroy = +[](void* p) { delete static_cast<RawT*>(p); };
    } else {
      assert(false && "Requested non-default-constructible resource was not inserted into World.");
      std::abort();
    }
  }
  return *static_cast<RawT*>(slot.ptr);
}

template <typename... Archetypes>
void World<Archetypes...>::sync_table() noexcept {
  [&]<usize... Is>(std::index_sequence<Is...>) {
    ((arch_ptrs_[Is] = &eastl::get<Is>(archetypes_)), ...);
  }(std::make_index_sequence<sizeof...(Archetypes)>{});
  table_ = WorldTable{
    &ent_registry_,
    arch_ptrs_.data(),
    kSigHashes.data(),
    sizeof...(Archetypes),
    &find_component_storage
  };
}

template <typename... Archetypes>
void* World<Archetypes...>::find_component_storage(
  const WorldTable& table,
  uint32_t arch_idx,
  uint64_t comp_type_id
) noexcept {
  void* found = nullptr;
  [&]<usize... Is>(std::index_sequence<Is...>) {
    auto match_arch = [&]<usize I>() {
      if (arch_idx == I) {
        using Arch = eastl::tuple_element_t<I, eastl::tuple<Archetypes...>>;
        auto& arch = *static_cast<Arch*>(table.archetypes[I]);

        auto match_comp = [&]<typename... Cs>(gen::List<Cs...>) {
          (void)((type_id<Cs>() == comp_type_id
            ? (found = static_cast<void*>(&arch.template get_row<Cs>()), true)
            : false) || ...);
        };
        match_comp(typename Arch::Components{});
      }
    };
    (match_arch.template operator()<Is>(), ...);
  }(std::make_index_sequence<sizeof...(Archetypes)>{});
  return found;
}

template <typename... Archetypes>
template <typename EntityType, typename... Cs>
Entity World<Archetypes...>::spawn(Cs&&... components) {
  using TargetSig = typename EntityType::Components;
  constexpr usize kArchIdx = index_of<TargetSig>();
  static_assert(kArchIdx < sizeof...(Archetypes), "EntityType archetype not registered in World.");

  auto& arch = eastl::get<kArchIdx>(archetypes_);
  const uint32_t row = static_cast<uint32_t>(arch.count);
  Entity created = ent_registry_.next(static_cast<uint32_t>(kArchIdx), row);
  arch.spawn(created, std::forward<Cs>(components)...);
  return created;
}

template <typename... Archetypes>
bool World<Archetypes...>::destroy(Entity e) {
  const EntityLocation* loc = ent_registry_.get_location(e);
  if (!loc) [[unlikely]] return false;

  // Eagerly clear all `EntityRef`s pointing to `e` before `e`'s slot is recycled
  back_refs_.invalidate_all(e, table_);

  const uint32_t arch_idx = loc->archetype_index;
  const uint32_t row = loc->row;

  Entity moved_entity = kDestroyTable[arch_idx](arch_ptrs_[arch_idx], row);
  if (moved_entity != e) {
    ent_registry_.update_row(moved_entity, row);
  }

  ++deleted_;
  return ent_registry_.free(e);
}

template <typename... Archetypes>
template <auto MemberPtr>
void World<Archetypes...>::bind_ref(Entity owner, Entity target) {
  if (!owner.is_valid() || !target.is_valid()) [[unlikely]] return;
  back_refs_.insert(target, BackRef<WorldTable>{owner, resolve_clearer<WorldTable, MemberPtr>()});
}

template <typename... Archetypes>
void World<Archetypes...>::flush_destroy() {
  ZoneScopedN("World::flush_destroy");
  destroy_buffer_.clear();

  destroy_events_.for_each_pending([&](const DestroyEvent& ev) {
    const EntityLocation* loc = ent_registry_.get_location(ev.entity);
    if (!loc) [[unlikely]] return;

    const uint32_t arch_idx = loc->archetype_index;
    const uint32_t row = loc->row;

    back_refs_.invalidate_all(ev.entity, table_);
    ent_registry_.free(ev.entity);
    destroy_buffer_.push_back(PendingDestroy{arch_idx, row, ev.entity});
    ++deleted_;
  });
  destroy_events_.clear_write_buffers();

  if (destroy_buffer_.empty()) return;

  std::sort(destroy_buffer_.begin(), destroy_buffer_.end(), [](const PendingDestroy& a, const PendingDestroy& b) {
    if (a.arch_idx != b.arch_idx) return a.arch_idx < b.arch_idx;
    return a.row > b.row;
  });

  for (const PendingDestroy& pd : destroy_buffer_) {
    Entity moved_entity = kDestroyTable[pd.arch_idx](arch_ptrs_[pd.arch_idx], pd.row);
    if (moved_entity != pd.entity) {
      ent_registry_.update_row(moved_entity, pd.row);
    }
  }
}

template <typename... Archetypes>
void World<Archetypes...>::flush_spawn() {
  ZoneScopedN("World::flush_spawn");
  constexpr usize kNumArchetypes = sizeof...(Archetypes);
  eastl::array<usize, kNumArchetypes> spawn_counts{};
  bool any_spawns = false;

  spawn_events_.for_each_pending([&](const SpawnEvent& ev) {
    spawn_counts[ev.arch_idx]++;
    any_spawns = true;
  });

  if (!any_spawns) return;

  [&]<usize... Is>(std::index_sequence<Is...>) {
    auto reserve_arch = [&]<usize I>() {
      if (spawn_counts[I] > 0) {
        auto& arch = eastl::get<I>(archetypes_);
        arch.reserve(arch.count + spawn_counts[I]);
      }
    };
    (reserve_arch.template operator()<Is>(), ...);
  }(std::make_index_sequence<kNumArchetypes>());

  spawn_events_.for_each_pending([&](SpawnEvent& ev) {
    ev.replay(table_, ev.arch_idx, ev.data());
    ev.cleanup();
    ++spawned_;
  });
  spawn_events_.clear_write_buffers();
}

template <typename... Archetypes>
void World<Archetypes...>::flush_bind_refs() {
  ZoneScopedN("World::flush_bind_refs");
  bind_ref_events_.for_each_pending([&](const BindRefEvent& rec) {
    if (ent_registry_.get_location(rec.owner) && ent_registry_.get_location(rec.target)) {
      back_refs_.insert(rec.target, BackRef{rec.owner, rec.clear});
    }
  });
  bind_ref_events_.clear_write_buffers();
}

template <typename... Archetypes>
void World<Archetypes...>::flush_events() {
  ZoneScopedN("World::flush_events");
  for (const auto& flusher : event_flushers_) {
    flusher.swap(flusher.queue);
  }
}

} // namespace ecs
