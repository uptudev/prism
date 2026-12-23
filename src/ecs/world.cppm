module;
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>

#include <EABase/eabase.h>
#include <EASTL/algorithm.h>
#include <EASTL/array.h>
#include <EASTL/sort.h>
#include <EASTL/tuple.h>
#include <EASTL/type_traits.h>
#include <EASTL/unique_ptr.h>
#include <EASTL/utility.h>
#include <EASTL/vector.h>
#include <tracy/Tracy.hpp>

/**
 * Archetype-backed ECS World owning entity tables, registry, back-references,
 * and command buckets.
 */
export module world;
import aliases;
import archetypes;
import entities;
import generics;
import rng;
import thread_pool;
export import commands;
export import events;
export import view;

export namespace ecs {

  /// Concept satisfied by valid `Archetype<...>` specializations.
  template <typename T>
  concept ArchetypeTable = requires(T arch, Entity id, usize row) {
    typename T::Components;
    arch.count;
    arch.reserve(row);
    { arch.swap_and_pop(row) } -> std::same_as<Entity>;
  };

  inline a_usize g_next_resource_id{0};

  /// Returns a unique, monotonically increasing slot index for resource `T`.
  template <typename T>
  [[nodiscard]] usize resource_slot_index() noexcept {
    static const usize idx = g_next_resource_id.fetch_add(1, MEM_RLX);
    return idx;
  }

  template <ArchetypeTable... Archetypes>
  class World;

  /**
   * Instantiates a `World<Archetypes...>` from a `gen::List` of component
   * signature lists.
   */
  template <typename ArchetypeList>
  struct WorldFromList;

  template <typename... Archetypes>
  struct WorldFromList<gen::List<Archetypes...>> {
    using type = World<typename ListToArchetype<Archetypes>::type...>;
  };

  /**
   * Owns all compile-time `Archetypes...`, the `EntityRegistry`, eager
   * `BackRefTable`, and per-worker deferred command buckets.
   */
  template <ArchetypeTable... Archetypes>
  class World {
  public:
    template <typename WorldType, QueryParam... QueryParams>
    friend class View;

    explicit World(usize worker_count = 1) noexcept;

    /// Constructs a `World` sized for `worker_count` worker threads.
    [[nodiscard]] static World create(usize worker_count = 1) noexcept {
      return World(worker_count);
    }

    World(World&& other) noexcept;
    World& operator=(World&& other) noexcept;

    World(const World&) = delete;
    World& operator=(const World&) = delete;

    ~World() = default;

    /// Immediately spawns an entity into the archetype matching `EntityType`.
    template <EntitySchema EntityType, Component... Cs>
    [[nodiscard]] Entity spawn(Cs&&... components);

    /**
     * Immediately invalidates incoming `EntityRef`s, destroys `e` via
     * swap-and-pop, and recycles its ID.
     */
    bool destroy(Entity e);

    /**
     * Registers `owner`'s `EntityRef` field `MemberPtr` so it is cleared when
     * `target` is destroyed.
     */
    template <auto MemberPtr>
    requires EntityRefMember<MemberPtr>
    void bind_ref(Entity owner, Entity target);

    /// Replays all queued worker spawn buckets on the calling thread.
    void flush_spawn();

    /// Applies all queued worker destroy buckets on the calling thread.
    void flush_destroy();

    /// Applies all queued worker `bind_ref` buckets on the calling thread.
    void flush_bind_refs();

    /// Swaps all registered `EventQueue<T>` double-buffers for the next frame.
    void flush_events();

    /**
     * Flushes pending deferred destroys, spawns, reference bindings, and
     * events in order.
     */
    void flush() {
      flush_destroy();
      flush_spawn();
      flush_bind_refs();
      flush_events();
    }

    /// Returns a `Commands` buffer targeting the calling thread's buckets.
    [[nodiscard]] Commands commands() noexcept {
      return Commands{
        EventWriter<SpawnEvent>{&spawn_events_.local_buffer()},
        EventWriter<DestroyEvent>{&destroy_events_.local_buffer()},
        EventWriter<BindRefEvent>{&bind_ref_events_.local_buffer()},
        &table_
      };
    }

    /// Returns a query view over every archetype matching `QueryParams...`.
    template <QueryParam... QueryParams>
    [[nodiscard]] auto view() {
      return View<World<Archetypes...>, QueryParams...>(*this);
    }

    using ArchetypeTuple = eastl::tuple<Archetypes...>;

    /// Returns a reference to `Archetype` within the world.
    template <ArchetypeTable Archetype>
    requires gen::InList<Archetype, gen::List<Archetypes...>>
    [[nodiscard]] Archetype& get_archetype() noexcept {
      return eastl::get<Archetype>(archetypes_);
    }

    /// Returns mutable access to the tuple of all archetype storages.
    [[nodiscard]] ArchetypeTuple& archetypes() noexcept {
      return archetypes_;
    }

    /// Returns const access to the tuple of all archetype storages.
    [[nodiscard]] const ArchetypeTuple& archetypes() const noexcept {
      return archetypes_;
    }

    /// Returns the number of active worker threads/buckets.
    [[nodiscard]] usize worker_count() const noexcept {
      return worker_count_;
    }

    /// Gets the collision bucket for the calling worker index.
    [[nodiscard]] CollisionBucket& collision_bucket() noexcept {
      const usize idx =
        core::tls_local_queue ? (core::tls_worker_index + 1) : 0;
      assert(idx <= worker_count_);
      return buckets_[idx].collisions;
    }

    /**
     * Runs `fn` over every worker's collision bucket to reduce pairs for
     * parallel narrow-phase evaluation.
     */
    template <typename Fn>
    void for_each_collision_bucket(Fn&& fn) {
      for (usize i = 0; i <= worker_count_; ++i) {
        fn(buckets_[i].collisions);
      }
    }

     /// Returns mutable access to the underlying `EntityRegistry`.
    [[nodiscard]] constexpr EntityRegistry& entity_registry() noexcept {
      return ent_registry_;
    }

    /// Returns the compile-time number of registered archetypes.
    [[nodiscard]] constexpr usize get_archetype_count() const noexcept {
      return sizeof...(Archetypes);
    }

    /// Inserts or replaces singleton resource `T` on the world in O(1).
    template <typename T, typename... Args>
    T& insert_resource(Args&&... args) {
      using RawT = eastl::remove_cvref_t<T>;
      const usize idx = resource_slot_index<RawT>();
      if (idx >= resources_.size()) [[unlikely]] {
        resources_.resize(idx + 1);
      }
      auto created = eastl::make_unique<RawT>(eastl::forward<Args>(args)...);
      resources_[idx].ptr = ErasedResourcePtr(
        created.release(),
        +[](void* p) {
          eastl::unique_ptr<RawT> owned(static_cast<RawT*>(p));
        }
      );
      return *static_cast<RawT*>(resources_[idx].ptr.get());
    }

    /// Returns true if singleton resource `T` exists on the world.
    template <typename T>
    [[nodiscard]] bool has_resource() const noexcept {
      const usize idx = resource_slot_index<eastl::remove_cvref_t<T>>();
      return idx < resources_.size() && resources_[idx].ptr != nullptr;
    }

    /**
     * Fetches singleton resource `T&` in O(1), default-constructing it on
     * first access if `T` is default-constructible.
     */
    template <typename T>
    [[nodiscard]] T& resource();

    /// Fetches the calling worker's isolated deterministic RNG stream.
    [[nodiscard]] core::Rng& rng() {
      return resource<core::WorkerRngPool>().local();
    }

    /**
     * Fetches or initializes `EventQueue<T>` and registers it for
     * frame-boundary swapping.
     */
    template <typename T>
    [[nodiscard]] EventQueue<T>& event_queue() {
      using QueueT = EventQueue<eastl::remove_cvref_t<T>>;
      const usize idx = resource_slot_index<QueueT>();
      if (idx < resources_.size() && resources_[idx].ptr != nullptr) [[likely]] {
        return *static_cast<QueueT*>(resources_[idx].ptr.get());
      }
      std::scoped_lock lock(resource_mutex_);
      if (idx < resources_.size() && resources_[idx].ptr != nullptr) {
        return *static_cast<QueueT*>(resources_[idx].ptr.get());
      }
      QueueT& q = insert_resource<QueueT>(worker_count_);
      event_flushers_.push_back(EventFlusher{
        &q,
        +[](void* p) { static_cast<QueueT*>(p)->swap_buffers(); }
      });
      return q;
    }

    usize deleted_{0};
    usize spawned_{0};

  private:
    using ErasedResourcePtr = eastl::unique_ptr<void, void (*)(void*)>;

    struct WorkerBuckets {
      CollisionBucket collisions;
    };

    struct ResourceSlot {
      ErasedResourcePtr ptr{nullptr, +[](void*) {}};
    };

    template <typename TargetSig>
    static consteval usize index_of() noexcept {
      usize found = sizeof...(Archetypes);
      usize idx = 0;
      (void)(
        (
          eastl::is_same_v<typename Archetypes::Components, TargetSig>
            ? (found = idx, true)
            : (++idx, false)
        ) || ...
      );
      return found;
    }

    void sync_table() noexcept;

    static void* find_component_storage(
      const WorldTable& table,
      uint32_t arch_idx,
      uint64_t comp_type_id
    ) noexcept;

    using DestroyFn = Entity (*)(void* arch, uint32_t row);

    static constexpr eastl::array<DestroyFn, sizeof...(Archetypes)>
      DESTROY_TABLE{
        +[](void* raw, uint32_t row) -> Entity {
          return static_cast<Archetypes*>(raw)->swap_and_pop(row);
        }...
      };

    static constexpr eastl::array<uint64_t, sizeof...(Archetypes)> SIG_HASHES{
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
    eastl::unique_ptr<WorkerBuckets[]> buckets_;
    eastl::vector<PendingDestroy> destroy_buffer_;
    eastl::vector<ResourceSlot> resources_;
    eastl::vector<EventFlusher> event_flushers_;
    EventQueue<SpawnEvent> spawn_events_;
    EventQueue<DestroyEvent> destroy_events_;
    EventQueue<BindRefEvent> bind_ref_events_;
    mutable std::mutex resource_mutex_;
  };

  // --- World Implementation ---

  template <ArchetypeTable... Archetypes>
  World<Archetypes...>::World(usize worker_count) noexcept
    : worker_count_(worker_count > 0 ? worker_count : 1),
      buckets_(eastl::make_unique<WorkerBuckets[]>(worker_count_ + 1)),
      spawn_events_(worker_count_),
      destroy_events_(worker_count_),
      bind_ref_events_(worker_count_) {
    sync_table();
  }

  template <ArchetypeTable... Archetypes>
  World<Archetypes...>::World(World&& other) noexcept
    : archetypes_(eastl::move(other.archetypes_)),
      ent_registry_(eastl::move(other.ent_registry_)),
      back_refs_(eastl::move(other.back_refs_)),
      worker_count_(other.worker_count_),
      buckets_(eastl::move(other.buckets_)),
      resources_(eastl::move(other.resources_)),
      event_flushers_(eastl::move(other.event_flushers_)),
      spawn_events_(eastl::move(other.spawn_events_)),
      destroy_events_(eastl::move(other.destroy_events_)),
      bind_ref_events_(eastl::move(other.bind_ref_events_)) {
    other.worker_count_ = 0;
    other.resources_.clear();
    sync_table();
  }

  template <ArchetypeTable... Archetypes>
  World<Archetypes...>& World<Archetypes...>::operator=(World&& other) noexcept {
    if (this != &other) {
      archetypes_ = eastl::move(other.archetypes_);
      ent_registry_ = eastl::move(other.ent_registry_);
      back_refs_ = eastl::move(other.back_refs_);
      worker_count_ = other.worker_count_;
      buckets_ = eastl::move(other.buckets_);
      resources_ = eastl::move(other.resources_);
      event_flushers_ = eastl::move(other.event_flushers_);
      spawn_events_ = eastl::move(other.spawn_events_);
      destroy_events_ = eastl::move(other.destroy_events_);
      bind_ref_events_ = eastl::move(other.bind_ref_events_);
      other.worker_count_ = 0;
      other.resources_.clear();
      sync_table();
    }
    return *this;
  }

  template <ArchetypeTable... Archetypes>
  template <typename T>
  T& World<Archetypes...>::resource() {
    using RawT = eastl::remove_cvref_t<T>;
    const usize idx = resource_slot_index<RawT>();
    if (idx >= resources_.size()) [[unlikely]] {
      resources_.resize(idx + 1);
    }
    ResourceSlot& slot = resources_[idx];
    if (!slot.ptr) [[unlikely]] {
      if constexpr (eastl::is_default_constructible_v<RawT>) {
        return insert_resource<RawT>();
      } else {
        assert(
          false &&
          "Requested non-default-constructible resource was not inserted."
        );
        std::abort();
      }
    }
    return *static_cast<RawT*>(slot.ptr.get());
  }

  template <ArchetypeTable... Archetypes>
  void World<Archetypes...>::sync_table() noexcept {
    [&]<usize... Is>(eastl::index_sequence<Is...>) {
      ((arch_ptrs_[Is] = &eastl::get<Is>(archetypes_)), ...);
    }(eastl::make_index_sequence<sizeof...(Archetypes)>{});
    table_ = WorldTable{
      &ent_registry_,
      arch_ptrs_.data(),
      SIG_HASHES.data(),
      sizeof...(Archetypes),
      &find_component_storage
    };
  }

  template <ArchetypeTable... Archetypes>
  void* World<Archetypes...>::find_component_storage(
    const WorldTable& table,
    uint32_t arch_idx,
    uint64_t comp_type_id
  ) noexcept {
    void* found = nullptr;
    [&]<usize... Is>(eastl::index_sequence<Is...>) {
      auto match_arch = [&]<usize I>() {
        if (arch_idx == I) {
          using Arch = eastl::tuple_element_t<I, eastl::tuple<Archetypes...>>;
          auto& arch = *static_cast<Arch*>(table.archetypes[I]);

          auto match_comp = [&]<Component... Cs>(gen::List<Cs...>) {
            (void)(
              (
                type_id<Cs>() == comp_type_id
                  ? (found = static_cast<void*>(&arch.template get_row<Cs>()), true)
                  : false
              ) || ...
            );
          };
          match_comp(typename Arch::Components{});
        }
      };
      (match_arch.template operator()<Is>(), ...);
    }(eastl::make_index_sequence<sizeof...(Archetypes)>{});
    return found;
  }

  template <ArchetypeTable... Archetypes>
  template <EntitySchema EntityType, Component... Cs>
  Entity World<Archetypes...>::spawn(Cs&&... components) {
    using TargetSig = typename EntityType::Components;
    constexpr usize ARCH_IDX = index_of<TargetSig>();
    static_assert(
      ARCH_IDX < sizeof...(Archetypes),
      "EntityType archetype not registered in World."
    );

    auto& arch = eastl::get<ARCH_IDX>(archetypes_);
    const uint32_t row = static_cast<uint32_t>(arch.count);
    Entity created = ent_registry_.next(static_cast<uint32_t>(ARCH_IDX), row);
    arch.spawn(created, eastl::forward<Cs>(components)...);
    return created;
  }

  template <ArchetypeTable... Archetypes>
  bool World<Archetypes...>::destroy(Entity e) {
    const EntityLocation* loc = ent_registry_.get_location(e);
    if (!loc) [[unlikely]] return false;

    // Eagerly clear all `EntityRef`s pointing to `e` before slot is recycled
    back_refs_.invalidate_all(e, table_);

    const uint32_t arch_idx = loc->archetype_index;
    const uint32_t row = loc->row;

    Entity moved_entity = DESTROY_TABLE[arch_idx](arch_ptrs_[arch_idx], row);
    if (moved_entity != e) {
      ent_registry_.update_row(moved_entity, row);
    }

    ++deleted_;
    return ent_registry_.free(e);
  }

  template <ArchetypeTable... Archetypes>
  template <auto MemberPtr>
  requires EntityRefMember<MemberPtr>
  void World<Archetypes...>::bind_ref(Entity owner, Entity target) {
    if (!owner.is_valid() || !target.is_valid()) [[unlikely]] return;
    back_refs_.insert(
      target,
      BackRef<WorldTable>{owner, resolve_clearer<WorldTable, MemberPtr>()}
    );
  }

  template <ArchetypeTable... Archetypes>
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

    eastl::sort(
      destroy_buffer_.begin(),
      destroy_buffer_.end(),
      [](const PendingDestroy& a, const PendingDestroy& b) {
        if (a.arch_idx != b.arch_idx) return a.arch_idx < b.arch_idx;
        return a.row > b.row;
      }
    );

    for (const PendingDestroy& pd : destroy_buffer_) {
      Entity moved_entity =
        DESTROY_TABLE[pd.arch_idx](arch_ptrs_[pd.arch_idx], pd.row);
      if (moved_entity != pd.entity) {
        ent_registry_.update_row(moved_entity, pd.row);
      }
    }
  }

  template <ArchetypeTable... Archetypes>
  void World<Archetypes...>::flush_spawn() {
    ZoneScopedN("World::flush_spawn");
    constexpr usize NUM_ARCHETYPES = sizeof...(Archetypes);
    eastl::array<usize, NUM_ARCHETYPES> spawn_counts{};
    bool any_spawns = false;

    spawn_events_.for_each_pending([&](const SpawnEvent& ev) {
      spawn_counts[ev.arch_idx]++;
      any_spawns = true;
    });

    if (!any_spawns) return;

    [&]<usize... Is>(eastl::index_sequence<Is...>) {
      auto reserve_arch = [&]<usize I>() {
        if (spawn_counts[I] > 0) {
          auto& arch = eastl::get<I>(archetypes_);
          arch.reserve(arch.count + spawn_counts[I]);
        }
      };
      (reserve_arch.template operator()<Is>(), ...);
    }(eastl::make_index_sequence<NUM_ARCHETYPES>{});

    spawn_events_.for_each_pending([&](SpawnEvent& ev) {
      ev.replay(table_, ev.arch_idx, ev.data());
      ev.cleanup();
      ++spawned_;
    });
    spawn_events_.clear_write_buffers();
  }

  template <ArchetypeTable... Archetypes>
  void World<Archetypes...>::flush_bind_refs() {
    ZoneScopedN("World::flush_bind_refs");
    bind_ref_events_.for_each_pending([&](const BindRefEvent& rec) {
      if (
        ent_registry_.get_location(rec.owner) &&
        ent_registry_.get_location(rec.target)
      ) {
        back_refs_.insert(rec.target, BackRef{rec.owner, rec.clear});
      }
    });
    bind_ref_events_.clear_write_buffers();
  }

  template <ArchetypeTable... Archetypes>
  void World<Archetypes...>::flush_events() {
    ZoneScopedN("World::flush_events");
    for (const auto& flusher : event_flushers_) {
      flusher.swap(flusher.queue);
    }
  }

} // export namespace ecs
