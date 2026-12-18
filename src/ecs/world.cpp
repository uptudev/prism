module;
#include "EASTL/array.h"
#include "EASTL/tuple.h"
#include "EASTL/vector.h"
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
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
export import commands;
export import view;

export namespace ecs {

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

  /** Flushes pending deferred destroys, spawns, and reference bindings in order. */
  void flush() {
    flush_destroy();
    flush_spawn();
    flush_bind_refs();
  }

  /** Returns a `Commands` buffer targeting the calling thread's deferred buckets. */
  [[nodiscard]] Commands commands() noexcept {
    if (!core::tls_local_queue) [[unlikely]] {
      return Commands{nullptr, nullptr, nullptr, &table_};
    }
    const usize idx = core::tls_worker_index;
    assert(idx < worker_count_);
    auto& b = buckets_[idx];
    return Commands{&b.spawn, &b.destroy, &b.bind_refs, &table_};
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
    return buckets_[core::tls_worker_index].collisions;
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

  usize deleted_{0};
  usize spawned_{0};

private:
  struct WorkerBuckets {
    SpawnBucket spawn;
    DestroyBucket destroy;
    BindRefBucket bind_refs;
    CollisionBucket collisions;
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

  eastl::tuple<Archetypes...> archetypes_;
  EntityRegistry ent_registry_;
  BackRefTable<WorldTable> back_refs_;
  eastl::array<void*, sizeof...(Archetypes)> arch_ptrs_{};
  WorldTable table_{};
  usize worker_count_ = 0;
  std::unique_ptr<WorkerBuckets[]> buckets_;
  eastl::vector<PendingDestroy> destroy_buffer_;
};

// --- World Implementation ---

template <typename... Archetypes>
World<Archetypes...>::World() noexcept {
  const usize threads = core::ThreadPool::init().thread_count();
  worker_count_ = threads > 0 ? threads : 1;
  buckets_ = std::make_unique<WorkerBuckets[]>(worker_count_);
  sync_table();
}

template <typename... Archetypes>
World<Archetypes...>::World(World&& other) noexcept
: archetypes_(std::move(other.archetypes_)),
  ent_registry_(std::move(other.ent_registry_)),
  back_refs_(std::move(other.back_refs_)),
  worker_count_(other.worker_count_),
  buckets_(std::move(other.buckets_)) {
  other.worker_count_ = 0;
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
    other.worker_count_ = 0;
    sync_table();
  }
  return *this;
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
  destroy_buffer_.clear();

  for (usize i = 0; i < worker_count_; ++i) {
    auto& bucket = buckets_[i].destroy;
    if (bucket.entities.empty()) continue;

    for (Entity e : bucket.entities) {
      const EntityLocation* loc = ent_registry_.get_location(e);
      if (!loc) [[unlikely]] continue; // Already dead or duplicate destroy in same frame

      const uint32_t arch_idx = loc->archetype_index;
      const uint32_t row = loc->row;

      back_refs_.invalidate_all(e, table_);
      ent_registry_.free(e);
      destroy_buffer_.push_back(PendingDestroy{arch_idx, row, e});
      ++deleted_;
    }
    bucket.entities.clear();
  }

  if (destroy_buffer_.empty()) return;

  // Sort by archetype ascending, row descending so swap-and-pop never invalidates earlier rows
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
  constexpr usize kNumArchetypes = sizeof...(Archetypes);
  eastl::array<usize, kNumArchetypes> spawn_counts{};
  bool any_spawns = false;

  for (usize i = 0; i < worker_count_; ++i) {
    auto& bucket = buckets_[i].spawn;
    if (bucket.empty()) continue;
    any_spawns = true;

    const std::byte* base = bucket.byte_data();
    usize cursor = 0;
    const usize end = bucket.byte_size();
    while (cursor < end) {
      SpawnRecordHeader header;
      std::memcpy(&header, base + cursor, sizeof(SpawnRecordHeader));
      spawn_counts[header.arch_idx]++;
      cursor = header.next_offset;
    }
  }

  if (!any_spawns) return;

  // Pre-reserve target archetype columns once per frame before replaying
  [&]<usize... Is>(std::index_sequence<Is...>) {
    auto reserve_arch = [&]<usize I>() {
      if (spawn_counts[I] > 0) {
        auto& arch = eastl::get<I>(archetypes_);
        arch.reserve(arch.count + spawn_counts[I]);
      }
    };
    (reserve_arch.template operator()<Is>(), ...);
  }(std::make_index_sequence<kNumArchetypes>());

  for (usize i = 0; i < worker_count_; ++i) {
    auto& bucket = buckets_[i].spawn;
    if (bucket.empty()) continue;

    const std::byte* base = bucket.byte_data();
    usize cursor = 0;
    const usize end = bucket.byte_size();

    while (cursor < end) {
      SpawnRecordHeader header;
      std::memcpy(&header, base + cursor, sizeof(SpawnRecordHeader));

      header.replay(table_, header.arch_idx, base + header.payload_offset);
      ++spawned_;
      cursor = header.next_offset;
    }
    bucket.clear();
  }
}

template <typename... Archetypes>
void World<Archetypes...>::flush_bind_refs() {
  for (usize i = 0; i < worker_count_; ++i) {
    auto& bucket = buckets_[i].bind_refs;
    if (bucket.records.empty()) continue;
    for (const BindRefRecord& rec : bucket.records) {
      if (ent_registry_.get_location(rec.owner) && ent_registry_.get_location(rec.target)) {
        back_refs_.insert(rec.target, BackRef{rec.owner, rec.clear});
      }
    }
    bucket.records.clear();
  }
}

} // namespace ecs
