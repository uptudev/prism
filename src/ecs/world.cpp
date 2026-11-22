module;
#include "EASTL/array.h"
#include "EASTL/tuple.h"
#include "EASTL/fixed_vector.h"
#include "EASTL/vector.h"
#include <cassert>
#include <cstring>
#include <cstddef>
#include <thread>
#include <type_traits>
#include <span>
#include <string_view>
#include <algorithm>
#include <utility>

#if defined(_MSC_VER)
  #define LAMBDA_FORCE_INLINE [[msvc::forceinline]]
#elif defined(__GNUC__) || defined(__clang__)
  #define LAMBDA_FORCE_INLINE [[gnu::always_inline]]
#else
  #define LAMBDA_FORCE_INLINE
#endif

#if defined(_MSC_VER)
  #define LOOP_IVDEP __pragma(loop(ivdep))
#elif defined(__clang__)
  #define LOOP_IVDEP _Pragma("clang loop vectorize(enable) interleave(enable)")
#elif defined(__GNUC__)
  #define LOOP_IVDEP _Pragma("GCC ivdep")
#else
  #define LOOP_IVDEP
#endif

/**
 * Archetype-backed ECS World, parallel chunked View queries, and per-worker
 * deferred spawn/destroy command buffers.
 */
export module world;
import thread_pool;
import aliases;
import clock;
import entities;
import generics;
import archetypes;

export namespace ecs {

  template <typename WorldType, typename... QueryCs>
  class View;

  template <typename... Archetypes>
  class World;

  /**
   * Cache-line padded byte arena storing heterogeneously typed deferred spawn records
   * for a single worker thread.
   */
  struct alignas(64) SpawnBucket {
    eastl::vector<std::max_align_t> storage;

    usize byte_size() const noexcept { return storage.size() * sizeof(std::max_align_t); }
    std::byte* byte_data() noexcept { return reinterpret_cast<std::byte*>(storage.data()); }
    const std::byte* byte_data() const noexcept { return reinterpret_cast<const std::byte*>(storage.data()); }

    void resize_bytes(usize new_bytes) {
      const usize blocks = (new_bytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t);
      storage.resize(blocks);
    }

    void clear() noexcept { storage.clear(); }
    bool empty() const noexcept { return storage.empty(); }
  };

  constexpr usize align_up(usize value, usize alignment) noexcept {
    return (value + (alignment - 1)) & ~(alignment - 1);
  }

  /** Compile-time 64-bit FNV-1a type signature ID for matching `EntityType::Components` to an `Archetype`. */
  template <typename T>
  constexpr uint64_t type_id() noexcept {
#if defined(_MSC_VER)
    constexpr std::string_view name = __FUNCSIG__;
#else
    constexpr std::string_view name = __PRETTY_FUNCTION__;
#endif
    uint64_t hash = 14695981039346656037ull;
    for (char c : name) {
      hash ^= static_cast<uint8_t>(c);
      hash *= 1099511628211ull;
    }
    return hash;
  }

  /**
   * Non-owning table of raw archetype pointers + `EntityRegistry*` owned by `World`.
   * Allows `Commands` to resolve `EntityType`'s target archetype in O(1) without `WorldType`.
   */
  struct WorldTable {
    EntityRegistry* registry = nullptr;
    void* const* archetypes = nullptr;
    const uint64_t* sig_hashes = nullptr;
    usize archetype_count = 0;

    template <typename TargetSig>
    usize find_archetype_index() const noexcept {
      constexpr uint64_t target = type_id<TargetSig>();
      for (usize i = 0; i < archetype_count; ++i) {
        if (sig_hashes[i] == target) return i;
      }
      return static_cast<usize>(-1);
    }
  };

  /**
   * Header preceding each variable-size component pack inside a `SpawnBucket`.
   */
  struct SpawnRecordHeader {
    uint32_t payload_offset;
    uint32_t next_offset;
    uint32_t arch_idx;
    void (*replay)(const WorldTable& table, uint32_t arch_idx, const std::byte* data);
  };

  /** Cache-line padded per-worker queue of entities marked for deferred destruction. */
  struct alignas(64) DestroyBucket {
    eastl::vector<Entity> entities;
  };

  /**
   * Recursive value pack used to serialize arbitrary component packs into a `SpawnBucket`
   * without heap allocations or virtual dispatch.
   */
  template <typename... Cs>
  struct TrivialPack {};

  template <typename First, typename... Rest>
  struct TrivialPack<First, Rest...> {
    First head;
    TrivialPack<Rest...> tail;

    template <typename ArchType, typename... Unpacked>
    void replay_to_arch(ArchType& arch, Entity id, Unpacked&&... unpacked) const {
      if constexpr (sizeof...(Rest) > 0) {
        tail.replay_to_arch(arch, id, std::forward<Unpacked>(unpacked)..., head);
      } else {
        arch.spawn(id, std::forward<Unpacked>(unpacked)..., head);
      }
    }
  };

  /** Converts a `gen::List<Cs...>` into its corresponding `Archetype<Cs...>` type. */
  template <typename TList>
  struct ListToArchetype;

  template <typename... Cs>
  struct ListToArchetype<gen::List<Cs...>> {
    using type = Archetype<Cs...>;
  };

  /** Instantiates a `World<Archetypes...>` from a `gen::List` of component signature lists. */
  template <typename ArchetypeList>
  struct WorldFromList;

  template <typename... Archetypes>
  struct WorldFromList<gen::List<Archetypes...>> {
    using type = World<typename ListToArchetype<Archetypes>::type...>;
  };

  /**
   * Concrete per-worker command buffer passed to systems.
   * No `.template` needed: call `cmd.spawn<Bullet>(...)` and `cmd.destroy(e)` directly.
   */
  class Commands {
  public:
    constexpr Commands(SpawnBucket* spawn_bucket, DestroyBucket* destroy_bucket, const WorldTable* table) noexcept
      : spawn_bucket_(spawn_bucket), destroy_bucket_(destroy_bucket), table_(table) {}

    template <typename EntityType, typename... Cs>
    void spawn(Cs&&... components) const {
      assert(("Main thread can't call `cmd.spawn()`; use `world.spawn()` instead.", spawn_bucket_ != nullptr));

      using TargetSig = typename EntityType::Components;
      using TargetArch = typename ListToArchetype<TargetSig>::type;
      using PackType = TrivialPack<std::decay_t<Cs>...>;

      static const uint32_t arch_idx = static_cast<uint32_t>(table_->find_archetype_index<TargetSig>());
      assert(("EntityType archetype not registered in World.", arch_idx != static_cast<uint32_t>(-1)));

      constexpr usize kPayloadAlign = alignof(PackType);
      constexpr usize kHeaderAlign = alignof(SpawnRecordHeader);

      const usize header_offset = align_up(spawn_bucket_->byte_size(), kHeaderAlign);
      const usize payload_offset = align_up(header_offset + sizeof(SpawnRecordHeader), kPayloadAlign);
      const usize next_offset = align_up(payload_offset + sizeof(PackType), kHeaderAlign);

      SpawnRecordHeader header{
        static_cast<uint32_t>(payload_offset),
        static_cast<uint32_t>(next_offset),
        arch_idx,
        &replay_direct<TargetArch, PackType>
      };

      // memcpy the header to avoid unaligned store UB after arbitrary `PackType` alignments
      spawn_bucket_->resize_bytes(next_offset);
      std::byte* base = spawn_bucket_->byte_data();
      std::memcpy(base + header_offset, &header, sizeof(SpawnRecordHeader));
      new (base + payload_offset) PackType{std::forward<Cs>(components)...};
    }

    void destroy(Entity e) const {
      assert(("Main thread can't call `cmd.destroy()`; use `world.destroy()` instead.", destroy_bucket_ != nullptr));
      destroy_bucket_->entities.push_back(e);
    }

  private:
    template <typename TargetArch, typename PackType>
    static void replay_direct(const WorldTable& table, uint32_t arch_idx, const std::byte* data) {
      auto& arch = *static_cast<TargetArch*>(table.archetypes[arch_idx]);
      const auto* pack = reinterpret_cast<const PackType*>(data);

      const uint32_t row = static_cast<uint32_t>(arch.count);
      Entity created = table.registry->next(arch_idx, row);

      if constexpr (std::is_empty_v<PackType>) {
        arch.spawn(created);
      } else {
        pack->replay_to_arch(arch, created);
      }
      if constexpr (!std::is_trivially_destructible_v<PackType>) {
        pack->~PackType();
      }
    }

    SpawnBucket* spawn_bucket_;
    DestroyBucket* destroy_bucket_;
    const WorldTable* table_;
  };
  /**
   * Owns all compile-time `Archetypes...`, the `EntityRegistry`, and per-worker
   * deferred command buckets.
   */
  template <typename... Archetypes>
  class World {
  public:
    template <typename WorldType, typename... QueryCs>
    friend class View;

    World() noexcept { sync_table(); }
    static World create() noexcept { return World(); }

    World(World&& other) noexcept
      : archetypes_(std::move(other.archetypes_)),
        ent_registry_(std::move(other.ent_registry_)),
        spawn_buckets_(std::move(other.spawn_buckets_)),
        destroy_buckets_(std::move(other.destroy_buckets_)) {
      sync_table();
    }

    World& operator=(World&& other) noexcept {
      if (this != &other) {
        archetypes_ = std::move(other.archetypes_);
        ent_registry_ = std::move(other.ent_registry_);
        spawn_buckets_ = std::move(other.spawn_buckets_);
        destroy_buckets_ = std::move(other.destroy_buckets_);
        sync_table();
      }
      return *this;
    }

    World(const World&) = delete;
    World& operator=(const World&) = delete;

    /** Immediately spawns an entity into the archetype matching `EntityType::Components`. */
    template <typename EntityType, typename... Cs>
    Entity spawn(Cs &&...);

    /** Records a spawn command into the calling worker's `SpawnBucket` (worker threads only). */
    template <typename EntityType, typename... Cs>
    void defer_spawn(Cs &&...components) {
      commands().template spawn<EntityType>(std::forward<Cs>(components)...);
    }

    /** Replays all queued worker spawn buckets on the calling thread and clears them. */
    void flush_spawn();

    /** Immediately destroys `e` via swap-and-pop and recycles its ID. */
    bool destroy(Entity e);

    /** Records `e` for deletion in the calling worker's `DestroyBucket` (worker threads only). */
    void defer_destroy(Entity e) {
      commands().destroy(e);
    }

    /** Applies all queued worker destroy buckets on the calling thread and clears them. */
    void flush_destroy();

    /** Flushes pending deferred destroys followed by pending deferred spawns. */
    void flush() {
      flush_destroy();
      flush_spawn();
    }

    /** Returns a `Commands` buffer targeting the calling thread's deferred buckets. */
    Commands commands() noexcept {
      const usize idx = core::tls_local_queue ? core::tls_worker_index : 0;
      return Commands{&spawn_buckets_[idx], &destroy_buckets_[idx], &table_};
    }

    constexpr EntityRegistry& entity_registry() { return ent_registry_; }

    /** Returns a query view over every archetype containing all of `QueryCs...`. */
    template <typename... QueryCs>
    auto view() { return View<World<Archetypes...>, QueryCs...>(*this); }

    constexpr usize get_archetype_count() {
      return eastl::tuple_size<decltype(archetypes_)>::value;
    }

  private:
    void sync_table() noexcept {
      [&]<usize... Is>(std::index_sequence<Is...>) {
        ((arch_ptrs_[Is] = &eastl::get<Is>(archetypes_)), ...);
      }(std::make_index_sequence<sizeof...(Archetypes)>{});
      table_ = WorldTable{&ent_registry_, arch_ptrs_.data(), kSigHashes.data(), sizeof...(Archetypes)};
    }

    static constexpr eastl::array<uint64_t, sizeof...(Archetypes)> kSigHashes{
      type_id<typename Archetypes::Components>()...
    };

    eastl::tuple<Archetypes...> archetypes_;
    EntityRegistry ent_registry_;
    eastl::array<void*, sizeof...(Archetypes)> arch_ptrs_{};
    WorldTable table_{};
    eastl::array<SpawnBucket, core::kMaxThreads> spawn_buckets_;
    eastl::array<DestroyBucket, core::kMaxThreads> destroy_buckets_;
  };

  /**
   * Non-owning query view matching all archetypes containing `QueryCs...`.
   */
  template <typename WorldType, typename... QueryCs>
  class View {
    WorldType& world_;

    struct ArchetypeContext {
      Entity* entities;
      WorldType* world;
      eastl::tuple<ComponentStorage<QueryCs>*...> component_arrays;
      float dt;
      a_usize* pending_counter;
    };

    struct ChunkJob {
      const ArchetypeContext* ctx;
      usize start;
      usize end;
    };

    template <typename SystemType>
    static void execute_chunk_job(void* raw_payload);

    template <typename Arch, typename Fn>
    void iterate_archetype(Arch& arch, Fn&& fn);

  public:
    explicit View(WorldType& w) : world_(w) {}

    /** Iterates matching entities synchronously on the calling thread. */
    template <typename Fn> void each(Fn&& fn);

    /**
     * Splits matching archetypes into ~128 contiguous chunks, pushes them onto the
     * active worker's `JobQueue`, and helps drain jobs until all chunks finish.
     */
    template <typename SystemType> void par_each(float dt);
  };
  template <typename WorldType, typename... QueryCs>
  template <typename SystemType>
  void View<WorldType, QueryCs...>::par_each(float dt) {
    constexpr usize kMaxTotalChunks = 1024;

    usize total_matching_entities = 0;
    eastl::apply([&](auto&... archs) {
      auto count_arch = [&](auto& arch) {
        if constexpr (gen::HasAllComponents<typename std::decay_t<decltype(arch)>::Components, QueryCs...>) {
          total_matching_entities += arch.count;
        }
      };
      (count_arch(archs), ...);
    }, world_.archetypes_);

    if (total_matching_entities == 0) return;

    constexpr usize kMinChunkSize = 64;
    constexpr usize kTargetChunks = 128;
    const usize raw_chunk = std::max(kMinChunkSize, (total_matching_entities + kTargetChunks - 1) / kTargetChunks);
    const usize chunk_size = align_up(raw_chunk, 16);


    a_usize pending_jobs{0};
    core::JobQueue* local_queue = core::tls_local_queue;

    eastl::fixed_vector<ArchetypeContext, 64, true> contexts;
    eastl::fixed_vector<ChunkJob, kMaxTotalChunks, true> jobs;

    auto build_chunks = [&](auto& arch) {
      if constexpr (gen::HasAllComponents<typename std::decay_t<decltype(arch)>::Components, QueryCs...>) {
        const usize total_entities = arch.count;
        if (total_entities == 0) return;

        contexts.push_back(ArchetypeContext{
          arch.get_entities().data(),
          &world_,
          eastl::make_tuple(&arch.template get_row<QueryCs>()...),
          dt,
          &pending_jobs
        });
        const auto* ctx_ptr = &contexts.back();

        for (usize start = 0; start < total_entities; start += chunk_size) {
          usize end = std::min(start + chunk_size, total_entities);
          jobs.push_back(ChunkJob{ctx_ptr, start, end});
        }
      }
    };

    eastl::apply([&](auto&... archs) {
      (build_chunks(archs), ...);
    }, world_.archetypes_);

    if (jobs.empty()) return;

    pending_jobs.store(jobs.size(), mem_rlx);

    for (auto& job_data : jobs) {
      core::Job job(execute_chunk_job<SystemType>, &job_data);
      if (!core::try_push_local_job(local_queue, job)) {
        execute_chunk_job<SystemType>(&job_data);
      }
    }

    core::notify_workers();

    // help pop and run local chunks while waiting for stolen chunks to finish
    while (pending_jobs.load(mem_acq) > 0) {
      if (auto job = core::try_pop_local_job(local_queue)) {
        job->execute();
        continue;
      }
      core::cpu_pause();
    }
  }

  template <typename WorldType, typename... QueryCs>
  template <typename SystemType>
  void View<WorldType, QueryCs...>::execute_chunk_job(void* raw_payload) {
    auto* payload = static_cast<ChunkJob*>(raw_payload);
    const auto* ctx = payload->ctx;
    const float dt = ctx->dt;
    const usize start = payload->start;
    const usize end = payload->end;
    const uint32_t count = static_cast<uint32_t>(end - start);
    Entity* __restrict entities = ctx->entities + start;

    /*
     * Recursively unpack each column's `__restrict` pointers and pre-offset by `start`
     * so the inner `uint32_t` loop stays free of 64-bit pointer arithmetic and auto-vectorizes.
     */
    auto unpack_all = [&](auto&& self, auto&& bound_getters, auto* first_col, auto*... rest_cols) LAMBDA_FORCE_INLINE {
      first_col->with_ptrs(first_col->span(), [&](auto* __restrict... ptrs) LAMBDA_FORCE_INLINE {
        auto getter = [=, ...ptrs = (ptrs + start)](uint32_t idx) LAMBDA_FORCE_INLINE -> decltype(auto) {
          return std::remove_pointer_t<decltype(first_col)>::make_ref(idx, ptrs...);
        };
        auto next_getters = eastl::tuple_cat(bound_getters, eastl::make_tuple(getter));
        if constexpr (sizeof...(rest_cols) > 0) {
          self(self, next_getters, rest_cols...);
        } else {
          eastl::apply([&](auto... component_getters) LAMBDA_FORCE_INLINE {
            const uint32_t n = count;
            const float local_dt = dt;
            if constexpr (requires { SystemType::update(std::declval<Commands>(), entities[0], component_getters(0)..., local_dt); }) {
              Commands cmd = ctx->world->commands();
              LOOP_IVDEP
              for (uint32_t i = 0; i < n; ++i) {
                SystemType::update(cmd, entities[i], component_getters(i)..., local_dt);
              }
            } else if constexpr (requires { SystemType::update(std::declval<Commands>(), component_getters(0)..., local_dt); }) {
              Commands cmd = ctx->world->commands();
              LOOP_IVDEP
              for (uint32_t i = 0; i < n; ++i) {
                SystemType::update(cmd, component_getters(i)..., local_dt);
              }
            } else if constexpr (requires { SystemType::update(entities[0], component_getters(0)..., local_dt); }) {
              LOOP_IVDEP
              for (uint32_t i = 0; i < n; ++i) {
                SystemType::update(entities[i], component_getters(i)..., local_dt);
              }
            } else {
              LOOP_IVDEP
              for (uint32_t i = 0; i < n; ++i) {
                SystemType::update(component_getters(i)..., local_dt);
              }
            }
          }, next_getters);
        }
      });
    };
    eastl::apply([&](ComponentStorage<QueryCs>*... raw_cols) LAMBDA_FORCE_INLINE {
      unpack_all(unpack_all, eastl::tuple<>{}, raw_cols...);
    }, ctx->component_arrays);

    ctx->pending_counter->fetch_sub(1, mem_rel);
  }

  template <typename WorldType, typename... QueryCs>
  template <typename Fn>
  void View<WorldType, QueryCs...>::each(Fn &&fn) {
    eastl::apply([&](auto &...archs) {
      (iterate_archetype(archs, std::forward<Fn>(fn)), ...);
    }, world_.archetypes_);
  }

  template <typename WorldType, typename... QueryCs>
  template <typename Arch, typename Fn>
  void View<WorldType, QueryCs...>::iterate_archetype(Arch &arch, Fn &&fn) {
    if constexpr (gen::HasAllComponents<typename Arch::Components, QueryCs...>) {
      const usize n = arch.count;
      if (n == 0) return;

      Entity* entities_ptr = arch.get_entities().data();
      eastl::tuple<ComponentStorage<QueryCs>*...> cols = eastl::make_tuple(&arch.template get_row<QueryCs>()...);

      for (usize i = 0; i < n; ++i) {
        eastl::apply([&](ComponentStorage<QueryCs>*... arrays) {
          fn(entities_ptr[i], arrays->get(i)...);
        }, cols);
      }
    }
  }

  template <typename... Archetypes>
  template <typename EntityType, typename... Cs>
  Entity World<Archetypes...>::spawn(Cs &&...components) {
    Entity created{};

    auto dispatch_spawn = [&]<usize... Is>(std::index_sequence<Is...>) {
      auto try_spawn = [&]<usize I>() {
        auto& arch = eastl::get<I>(archetypes_);
        using ArchSig = typename std::decay_t<decltype(arch)>::Components;
        using TargetSig = typename EntityType::Components;

        if constexpr (std::is_same_v<ArchSig, TargetSig>) {
          const uint32_t row = static_cast<uint32_t>(arch.count);
          created = entity_registry().next(static_cast<uint32_t>(I), row);
          arch.spawn(created, std::forward<Cs>(components)...);
        }
      };
      (try_spawn.template operator()<Is>(), ...);
    };

    dispatch_spawn(std::make_index_sequence<sizeof...(Archetypes)>{});
    return created;
  }

  template <typename... Archetypes>
  bool World<Archetypes...>::destroy(Entity e) {
    const EntityLocation* loc = ent_registry_.get_location(e);
    if (!loc) return false;

    const uint32_t arch_idx = loc->archetype_index;
    const uint32_t row = loc->row;

    auto dispatch_destroy = [&]<usize... Is>(std::index_sequence<Is...>) {
      auto try_destroy = [&]<usize I>() {
        if (arch_idx == I) {
          auto& arch = eastl::get<I>(archetypes_);
          Entity moved_entity = arch.swap_and_pop(row);
          ent_registry_.update_row(moved_entity, row);
        }
      };
      (try_destroy.template operator()<Is>(), ...);
    };

    dispatch_destroy(std::make_index_sequence<sizeof...(Archetypes)>{});
    return ent_registry_.free(e);
  }

  template <typename... Archetypes>
  void World<Archetypes...>::flush_destroy() {
    for (auto& bucket : destroy_buckets_) {
      if (bucket.entities.empty()) continue;
      for (Entity e : bucket.entities) destroy(e);
      bucket.entities.clear(); // keeps heap capacity warm
    }
  }

  template <typename... Archetypes>
  void World<Archetypes...>::flush_spawn() {
    for (auto& bucket : spawn_buckets_) {
      if (bucket.empty()) continue;

      const std::byte* base = bucket.byte_data();
      usize cursor = 0;
      const usize end = bucket.byte_size();

      while (cursor < end) {
        SpawnRecordHeader header;
        std::memcpy(&header, base + cursor, sizeof(SpawnRecordHeader));

        header.replay(table_, header.arch_idx, base + header.payload_offset);
        cursor = header.next_offset;
      }

      bucket.clear();
    }
  }

} // namespace ecs
