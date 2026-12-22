module;
#include "EASTL/fixed_vector.h"
#include "EASTL/tuple.h"
#include "EASTL/vector.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

#include "../core/macros.hpp"

/**
 * Strongly-typed entity references with eager invalidation on target destruction.
 */
export module refs;
import aliases;
import archetypes;
import entities;
import generics;

export namespace ecs {

  /** Compile-time 64-bit FNV-1a type signature ID. */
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
   * 64-bit entity handle stored inside components.
   * Automatically cleared to invalid (`Entity{}`) by `World` when the referenced entity dies.
   */
  struct EntityRef {
    Entity target{};

    constexpr bool is_valid() const noexcept { return target.is_valid(); }
    constexpr explicit operator bool() const noexcept { return is_valid(); }
    constexpr void clear() noexcept { target = Entity{}; }
    constexpr bool operator==(const EntityRef&) const noexcept = default;
  };

  /** Extracts the owning struct type `C` from a member pointer `M C::*`. */
  template <typename T>
  struct MemberOwner;

  template <typename C, typename M>
  struct MemberOwner<M C::*> {
    using type = C;
  };

  /** Type-erased callback that locates `owner` in `WorldTable` and clears its `EntityRef` column slot. */
  template <typename WorldTableType>
  using ClearRefFn = void (*)(const WorldTableType& table, Entity owner);

  template <typename WorldTableType>
  struct BackRef {
    Entity owner;
    ClearRefFn<WorldTableType> clear;
  };

  /**
   * Maps a compile-time member pointer `&Component::field` to its SoA column index `FieldIdx`.
   */
  template <typename Component, auto MemberPtr>
  struct MemberColumnIndex {
    static usize resolve() noexcept {
      Component dummy{};
      auto refs = gen::AggregateTraits<Component>::to_tuple(dummy);
      const void* target_addr = &(dummy.*MemberPtr);

      usize found = static_cast<usize>(-1);
      [&]<usize... Is>(std::index_sequence<Is...>) {
        auto check = [&]<usize I>() {
          if (static_cast<const void*>(&eastl::get<I>(refs)) == target_addr) {
            found = I;
          }
        };
        (check.template operator()<Is>(), ...);
      }(std::make_index_sequence<eastl::tuple_size_v<decltype(refs)>>{});

      return found;
    }
  };

  /**
   * Typeless clearer instantiated per `(Component, FieldIdx)` pair.
   * Queries `table.get_storage` for `Component`'s SoA table and clears `column[row]`.
   */
  template <typename WorldTableType, typename Component, usize FieldIdx>
  void clear_component_ref(const WorldTableType& table, Entity owner) {
    const EntityLocation* loc = table.registry->get_location(owner);
    if (!loc) [[unlikely]] return; // owner already died

    void* raw_storage = table.get_storage(table, loc->archetype_index, type_id<Component>());
    if (!raw_storage) [[unlikely]] return;

    auto* storage = static_cast<ComponentStorage<Component>*>(raw_storage);
    eastl::get<FieldIdx>(storage->columns)[loc->row].clear();
  }

  /**
   * Resolves a typeless `ClearRefFn<WorldTableType>` for `&Component::field` without needing `WorldType`.
   */
  template <typename WorldTableType, auto MemberPtr>
  ClearRefFn<WorldTableType> resolve_clearer() noexcept {
    using Component = typename MemberOwner<decltype(MemberPtr)>::type;
    static const usize col_idx = MemberColumnIndex<Component, MemberPtr>::resolve();
    constexpr usize kNumFields = gen::FieldCount<Component>::value;

    ClearRefFn<WorldTableType> fn = nullptr;
    [&]<usize... Is>(std::index_sequence<Is...>) {
      auto match = [&]<usize I>() {
        if (col_idx == I) {
          fn = &clear_component_ref<WorldTableType, Component, I>;
        }
      };
      (match.template operator()<Is>(), ...);
    }(std::make_index_sequence<kNumFields>{});

    assert(("MemberPtr did not match an EntityRef field in Component.", fn != nullptr));
    return fn;
  }

  /**
   * Flat open-addressing hash table mapping `target_entity.id -> RefList`.
   * Uses Fibonacci hashing + linear probing with tombstone deletion.
   */
  template <typename WorldTableType>
  class BackRefTable {
  public:
    using Entry = BackRef<WorldTableType>;
    using RefList = eastl::fixed_vector<Entry, 4, true>;

    BackRefTable() { resize(64); }

    void insert(Entity target, Entry ref) {
      if (!target.is_valid()) [[unlikely]] return;
      if ((count_ + tombstones_ + 1) * 4 >= slots_.size() * 3) [[unlikely]] {
        resize(slots_.size() * 2);
      }

      usize idx = hash(target.id) & mask_;
      usize first_tombstone = static_cast<usize>(-1);

      while (true) {
        Slot& s = slots_[idx];
        if (s.key == kEmpty) {
          Slot& dst = (first_tombstone != static_cast<usize>(-1)) ? slots_[first_tombstone] : s;
          if (dst.key == kTombstone) --tombstones_;
          dst.key = target.id;
          dst.refs.clear();
          dst.refs.push_back(ref);
          ++count_;
          return;
        }
        if (s.key == kTombstone && first_tombstone == static_cast<usize>(-1)) {
          first_tombstone = idx;
        } else if (s.key == target.id) {
          for (const auto& existing : s.refs) {
            if (existing.owner.id == ref.owner.id && existing.clear == ref.clear) return;
          }
          s.refs.push_back(ref);
          return;
        }
        idx = (idx + 1) & mask_;
      }
    }

    /** Eagerly clears every `EntityRef` pointing to `target` and removes `target`'s slot. */
    void invalidate_all(Entity target, const WorldTableType& table) {
      if (!target.is_valid() || count_ == 0) [[unlikely]] return;

      usize idx = hash(target.id) & mask_;
      while (true) {
        Slot& s = slots_[idx];
        if (s.key == kEmpty) return;
        if (s.key == target.id) {
          for (const Entry& ref : s.refs) {
            ref.clear(table, ref.owner);
          }
          s.refs.clear();
          s.key = kTombstone;
          --count_;
          ++tombstones_;
          return;
        }
        idx = (idx + 1) & mask_;
      }
    }

  private:
    static constexpr usize kEmpty = static_cast<usize>(-1);
    static constexpr usize kTombstone = static_cast<usize>(-2);

    struct Slot {
      usize key = kEmpty;
      RefList refs;
    };

    static constexpr usize hash(usize x) noexcept {
      x ^= x >> 30;
      x *= 0xbf58476d1ce4e5b9ull;
      x ^= x >> 27;
      x *= 0x94d049bb133111ebull;
      x ^= x >> 31;
      return x;
    }

    NO_INLINE void resize(usize new_cap) {
      eastl::vector<Slot> old = std::move(slots_);
      slots_.clear();
      slots_.resize(new_cap);
      mask_ = new_cap - 1;
      count_ = 0;
      tombstones_ = 0;

      for (auto& s : old) {
        if (s.key != kEmpty && s.key != kTombstone) {
          for (const auto& ref : s.refs) {
            insert(Entity{s.key}, ref);
          }
        }
      }
    }

    eastl::vector<Slot> slots_;
    usize mask_ = 0;
    usize count_ = 0;
    usize tombstones_ = 0;
  };

} // namespace ecs
