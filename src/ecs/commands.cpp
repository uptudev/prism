module;
#include "EASTL/vector.h"
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>
#include "../core/macros.hpp"

/**
 * Per-worker deferred spawn/destroy/bind_ref command buffers and type-erased World dispatch table.
 */
export module commands;
import aliases;
import archetypes;
import entities;
import generics;
export import refs;

export namespace ecs {

  constexpr usize align_up(usize value, usize alignment) noexcept {
    return (value + (alignment - 1)) & ~(alignment - 1);
  }

  /** Converts a `gen::List<Cs...>` into its corresponding `Archetype<Cs...>` type. */
  template <typename TList>
  struct ListToArchetype;

  template <typename... Cs>
  struct ListToArchetype<gen::List<Cs...>> {
    using type = Archetype<Cs...>;
  };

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

  struct alignas(64) DestroyBucket {
    eastl::vector<Entity> entities;
  };

  struct CollisionPair {
    Entity a, b;
    uint16_t arch_a, arch_b;
    uint32_t row_a, row_b;
    float dist_sq, r_sum;
  };

  struct alignas(64) CollisionBucket {
    eastl::vector<CollisionPair> pairs;
  };

  /**
   * Non-owning table of raw archetype pointers + `EntityRegistry*` owned by `World`.
   * Allows `Commands` and `BackRefTable` to resolve archetypes and component columns
   * in O(1) without knowing `WorldType`.
   */
  struct WorldTable {
    EntityRegistry* registry = nullptr;
    void* const* archetypes = nullptr;
    const uint64_t* sig_hashes = nullptr;
    usize archetype_count = 0;
    void* (*get_storage)(const WorldTable& table, uint32_t arch_idx, uint64_t comp_type_id) = nullptr;

    template <typename TargetSig>
    usize find_archetype_index() const noexcept {
      constexpr uint64_t target = type_id<TargetSig>();
      for (usize i = 0; i < archetype_count; ++i) {
        if (sig_hashes[i] == target) return i;
      }
      return static_cast<usize>(-1);
    }
  };

  struct BindRefRecord {
    Entity owner;
    Entity target;
    ClearRefFn<WorldTable> clear;
  };

  struct alignas(64) BindRefBucket {
    eastl::vector<BindRefRecord> records;
  };

  struct SpawnRecordHeader {
    uint32_t payload_offset;
    uint32_t next_offset;
    uint32_t arch_idx;
    void (*replay)(const WorldTable& table, uint32_t arch_idx, const std::byte* data);
  };

  template <typename... Cs>
  struct TrivialPack {};

  template <typename First, typename... Rest>
  struct TrivialPack<First, Rest...> {
    NO_UNIQUE_ADDRESS First head;
    NO_UNIQUE_ADDRESS TrivialPack<Rest...> tail;

    template <typename ArchType, typename... Unpacked>
    void replay_to_arch(ArchType& arch, Entity id, Unpacked&&... unpacked) const {
      if constexpr (sizeof...(Rest) > 0) {
        tail.replay_to_arch(arch, id, std::forward<Unpacked>(unpacked)..., head);
      } else {
        arch.spawn(id, std::forward<Unpacked>(unpacked)..., head);
      }
    }
  };

  /**
   * Typeless per-worker command buffer passed to systems.
   */
  class Commands {
  public:
    constexpr Commands(
      SpawnBucket* spawn_bucket,
      DestroyBucket* destroy_bucket,
      BindRefBucket* bind_bucket,
      const WorldTable* table
    ) noexcept
      : spawn_bucket_(spawn_bucket),
        destroy_bucket_(destroy_bucket),
        bind_bucket_(bind_bucket),
        table_(table) {}

    template <typename EntityType, typename... Cs>
    void spawn(Cs&&... components) const;

    void destroy(Entity e) const {
      assert(("Main thread can't call `cmd.destroy()`; use `world.destroy()` instead.", destroy_bucket_ != nullptr));
      destroy_bucket_->entities.push_back(e);
    }

    /** Typeless deferred reference binding: `cmd.bind_ref<&Homing::target>(owner, target)`. */
    template <auto MemberPtr>
    void bind_ref(Entity owner, Entity target) const {
      assert(("Main thread can't call `cmd.bind_ref()`; use `world.bind_ref()` instead.", bind_bucket_ != nullptr));
      if (!owner.is_valid() || !target.is_valid()) [[unlikely]] return;

      static const ClearRefFn<WorldTable> clearer = resolve_clearer<WorldTable, MemberPtr>();
      bind_bucket_->records.push_back(BindRefRecord{owner, target, clearer});
    }

  private:
    template <typename TargetArch, typename PackType>
    static void replay_direct(const WorldTable& table, uint32_t arch_idx, const std::byte* data);

    SpawnBucket* spawn_bucket_;
    DestroyBucket* destroy_bucket_;
    BindRefBucket* bind_bucket_;
    const WorldTable* table_;
  };

  // --- Commands Implementation ---

  template <typename EntityType, typename... Cs>
  void Commands::spawn(Cs&&... components) const {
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

    spawn_bucket_->resize_bytes(next_offset);
    std::byte* base = spawn_bucket_->byte_data();
    std::memcpy(base + header_offset, &header, sizeof(SpawnRecordHeader));
    new (base + payload_offset) PackType{std::forward<Cs>(components)...};
  }

  template <typename TargetArch, typename PackType>
  void Commands::replay_direct(const WorldTable& table, uint32_t arch_idx, const std::byte* data) {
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

} // namespace ecs
