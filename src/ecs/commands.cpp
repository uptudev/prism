module;
#include "EASTL/vector.h"
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>
#include <utility>
#include "../core/macros.hpp"

/**
 * Event-backed deferred spawn/destroy/bind_ref commands and type-erased World dispatch table.
 */
export module commands;
import aliases;
import archetypes;
import entities;
import events;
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

  struct CollisionPair {
    uint16_t arch_a, arch_b;
    uint32_t row_a, row_b;
    float dist_sq, r_sum;
  };

  struct alignas(64) CollisionBucket {
    eastl::vector<CollisionPair> pairs;
  };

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

  // --- Built-in Command Event Payloads ---

  struct DestroyEvent {
    Entity entity;
  };

  struct BindRefEvent {
    Entity owner;
    Entity target;
    ClearRefFn<WorldTable> clear;
  };

  /**
   * Type-erased spawn command stored inside `EventQueue<SpawnEvent>`.
   * Uses inline storage up to 64 bytes (zero heap allocations for standard entities)
   * and falls back to heap allocation for oversized component packs.
   */
  struct SpawnEvent {
    static constexpr usize kInlineCap = 64;

    uint32_t arch_idx = 0;
    bool is_heap = false;
    void (*replay)(const WorldTable& table, uint32_t arch_idx, const std::byte* data) = nullptr;
    void (*destroy_payload)(std::byte* data) = nullptr;

    union {
      alignas(16) std::byte inline_buf[kInlineCap];
      std::byte* heap_buf;
    };

    SpawnEvent() noexcept : inline_buf{} {}

    SpawnEvent(SpawnEvent&& other) noexcept
      : arch_idx(other.arch_idx),
        is_heap(other.is_heap),
        replay(other.replay),
        destroy_payload(other.destroy_payload) {
      if (is_heap) {
        heap_buf = other.heap_buf;
        other.is_heap = false;
        other.destroy_payload = nullptr;
      } else {
        std::memcpy(inline_buf, other.inline_buf, kInlineCap);
        other.destroy_payload = nullptr;
      }
    }

    SpawnEvent& operator=(SpawnEvent&& other) noexcept {
      if (this != &other) {
        cleanup();
        arch_idx = other.arch_idx;
        is_heap = other.is_heap;
        replay = other.replay;
        destroy_payload = other.destroy_payload;
        if (is_heap) {
          heap_buf = other.heap_buf;
          other.is_heap = false;
          other.destroy_payload = nullptr;
        } else {
          std::memcpy(inline_buf, other.inline_buf, kInlineCap);
          other.destroy_payload = nullptr;
        }
      }
      return *this;
    }

    SpawnEvent(const SpawnEvent&) = delete;
    SpawnEvent& operator=(const SpawnEvent&) = delete;

    ~SpawnEvent() { cleanup(); }

    const std::byte* data() const noexcept { return is_heap ? heap_buf : inline_buf; }
    std::byte* data() noexcept { return is_heap ? heap_buf : inline_buf; }

    void cleanup() noexcept {
      if (destroy_payload) {
        destroy_payload(data());
        destroy_payload = nullptr;
      }
      if (is_heap) {
        ::operator delete(heap_buf, std::align_val_t{16});
        is_heap = false;
      }
    }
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
   * Lightweight command facade emitting `SpawnEvent`, `DestroyEvent`, and `BindRefEvent`
   * into per-worker `EventQueue` buffers.
   */
  class Commands {
  public:
    constexpr Commands(
      EventWriter<SpawnEvent> spawn_writer,
      EventWriter<DestroyEvent> destroy_writer,
      EventWriter<BindRefEvent> bind_writer,
      const WorldTable* table
    ) noexcept
      : spawn_writer_(spawn_writer),
        destroy_writer_(destroy_writer),
        bind_writer_(bind_writer),
        table_(table) {}

    template <typename EntityType, typename... Cs>
    void spawn(Cs&&... components) const;

    void destroy(Entity e) const {
      assert(("Commands requires valid EventWriter<DestroyEvent>.", destroy_writer_.buffer != nullptr));
      destroy_writer_.send(DestroyEvent{e});
    }

    template <auto MemberPtr>
    void bind_ref(Entity owner, Entity target) const {
      assert(("Commands requires valid EventWriter<BindRefEvent>.", bind_writer_.buffer != nullptr));
      if (!owner.is_valid() || !target.is_valid()) [[unlikely]] return;

      static const ClearRefFn<WorldTable> clearer = resolve_clearer<WorldTable, MemberPtr>();
      bind_writer_.send(BindRefEvent{owner, target, clearer});
    }

  private:
    template <typename TargetArch, typename PackType>
    static void replay_direct(const WorldTable& table, uint32_t arch_idx, const std::byte* data);

    EventWriter<SpawnEvent> spawn_writer_;
    EventWriter<DestroyEvent> destroy_writer_;
    EventWriter<BindRefEvent> bind_writer_;
    const WorldTable* table_;
  };

  // --- Commands Implementation ---

  template <typename EntityType, typename... Cs>
  void Commands::spawn(Cs&&... components) const {
    assert(("Commands requires valid EventWriter<SpawnEvent>.", spawn_writer_.buffer != nullptr));

    using TargetSig = typename EntityType::Components;
    using TargetArch = typename ListToArchetype<TargetSig>::type;
    using PackType = TrivialPack<std::decay_t<Cs>...>;

    static const uint32_t arch_idx = static_cast<uint32_t>(table_->find_archetype_index<TargetSig>());
    assert(("EntityType archetype not registered in World.", arch_idx != static_cast<uint32_t>(-1)));

    SpawnEvent& ev = spawn_writer_.emplace();
    ev.arch_idx = arch_idx;
    ev.replay = &replay_direct<TargetArch, PackType>;

    if constexpr (!std::is_trivially_destructible_v<PackType>) {
      ev.destroy_payload = +[](std::byte* d) { reinterpret_cast<PackType*>(d)->~PackType(); };
    }

    if constexpr (sizeof(PackType) <= SpawnEvent::kInlineCap && alignof(PackType) <= 16) {
      ev.is_heap = false;
      new (ev.inline_buf) PackType{std::forward<Cs>(components)...};
    } else {
      ev.is_heap = true;
      ev.heap_buf = static_cast<std::byte*>(::operator new(sizeof(PackType), std::align_val_t{16}));
      new (ev.heap_buf) PackType{std::forward<Cs>(components)...};
    }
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
  }

} // namespace ecs
