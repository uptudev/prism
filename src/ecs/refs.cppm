module;
#include <cassert>
#include <cstddef>
#include <cstdint>

#include <EASTL/fixed_vector.h>
#include <EASTL/string_view.h>
#include <EASTL/tuple.h>
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>
#include <EASTL/vector.h>

#include "../core/macros.hpp"

/**
 * Strongly-typed entity references with eager invalidation on target
 * destruction.
 */
export module refs;
import aliases;
import archetypes;
import entities;
import generics;

export namespace ecs {

  /// Compile-time 64-bit FNV-1a type signature ID.
  template <typename T>
  [[nodiscard]] constexpr uint64_t type_id() noexcept {
#if defined(_MSC_VER)
    constexpr eastl::string_view name = __FUNCSIG__;
#else
    constexpr eastl::string_view name = __PRETTY_FUNCTION__;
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
   * Automatically cleared to invalid (`Entity{}`) by `World` when the
   * referenced entity dies.
   */
  struct EntityRef {
    Entity target{};

    [[nodiscard]] constexpr bool is_valid() const noexcept {
      return target.is_valid();
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
      return is_valid();
    }

    constexpr void clear() noexcept { target = Entity{}; }

    [[nodiscard]] constexpr bool operator==(
      const EntityRef&
    ) const noexcept = default;
  };

  /// Extracts the owning struct type `C` and field type `M` from `M C::*`.
  template <typename T>
  struct MemberTraits;

  template <typename C, typename M>
  struct MemberTraits<M C::*> {
    using Owner = C;
    using Field = M;
  };

  /// Concept satisfied by pointers to `EntityRef` members on data components.
  template <auto MemberPtr>
  concept EntityRefMember =
    eastl::is_member_object_pointer_v<decltype(MemberPtr)> &&
    DataComponent<typename MemberTraits<decltype(MemberPtr)>::Owner> &&
    eastl::is_same_v<
      typename MemberTraits<decltype(MemberPtr)>::Field,
      EntityRef
    >;

  /**
   * Type-erased callback that locates `owner` in `WorldTable` and clears its
   * `EntityRef` column slot.
   */
  template <typename WorldTableType>
  using ClearRefFn = void (*)(const WorldTableType& table, Entity owner);

  /// Reverse-lookup edge linking a target entity back to an owning reference.
  template <typename WorldTableType>
  struct BackRef {
    Entity owner;
    ClearRefFn<WorldTableType> clear;
  };

  /**
   * Maps a compile-time member pointer `&Comp::field` to its SoA column index.
   */
  template <DataComponent Comp, auto MemberPtr>
  struct MemberColumnIndex {
    [[nodiscard]] static usize resolve() noexcept {
      Comp dummy{};
      auto refs = gen::AggregateTraits<Comp>::to_tuple(dummy);
      const void* target_addr = &(dummy.*MemberPtr);

      usize found = static_cast<usize>(-1);
      [&]<usize... Is>(eastl::index_sequence<Is...>) {
        auto check = [&]<usize I>() {
          if (static_cast<const void*>(&eastl::get<I>(refs)) == target_addr) {
            found = I;
          }
        };
        (check.template operator()<Is>(), ...);
      }(eastl::make_index_sequence<eastl::tuple_size_v<decltype(refs)>>{});

      return found;
    }
  };

  /**
   * Typeless clearer instantiated per `(Comp, FieldIdx)` pair.
   * Queries `table.get_storage` for `Comp`'s SoA table and clears `column[row]`.
   */
  template <typename WorldTableType, DataComponent Comp, usize FieldIdx>
  void clear_component_ref(const WorldTableType& table, Entity owner) {
    const EntityLocation* loc = table.registry->get_location(owner);
    if (!loc) [[unlikely]] return; // Owner already died

    void* raw_storage =
      table.get_storage(table, loc->archetype_index, type_id<Comp>());
    if (!raw_storage) [[unlikely]] return;

    auto* storage = static_cast<ComponentStorage<Comp>*>(raw_storage);
    eastl::get<FieldIdx>(storage->columns)[loc->row].clear();
  }

  /**
   * Resolves a typeless `ClearRefFn<WorldTableType>` for `&Comp::field`
   * without needing `WorldType`.
   */
  template <typename WorldTableType, auto MemberPtr>
  requires EntityRefMember<MemberPtr>
  [[nodiscard]] ClearRefFn<WorldTableType> resolve_clearer() noexcept {
    using Comp = typename MemberTraits<decltype(MemberPtr)>::Owner;
    static const usize COL_IDX =
      MemberColumnIndex<Comp, MemberPtr>::resolve();
    constexpr usize NUM_FIELDS = gen::FieldCount<Comp>::value;

    ClearRefFn<WorldTableType> fn = nullptr;
    [&]<usize... Is>(eastl::index_sequence<Is...>) {
      auto match = [&]<usize I>() {
        if (COL_IDX == I) {
          fn = &clear_component_ref<WorldTableType, Comp, I>;
        }
      };
      (match.template operator()<Is>(), ...);
    }(eastl::make_index_sequence<NUM_FIELDS>{});

    assert(
      ("MemberPtr did not match an EntityRef field in Component.", fn != nullptr)
    );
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

    /// Registers a back-reference edge from `target` to `ref.owner`.
    void insert(Entity target, Entry ref) {
      if (!target.is_valid()) [[unlikely]] return;
      if ((count_ + tombstones_ + 1) * 4 >= slots_.size() * 3) [[unlikely]] {
        resize(slots_.size() * 2);
      }

      usize idx = hash(target.id) & mask_;
      usize first_tombstone = static_cast<usize>(-1);

      while (true) {
        Slot& s = slots_[idx];
        if (s.key == EMPTY) {
          Slot& dst = (first_tombstone != static_cast<usize>(-1))
            ? slots_[first_tombstone]
            : s;
          if (dst.key == TOMBSTONE) --tombstones_;
          dst.key = target.id;
          dst.refs.clear();
          dst.refs.push_back(ref);
          ++count_;
          return;
        }
        if (s.key == TOMBSTONE && first_tombstone == static_cast<usize>(-1)) {
          first_tombstone = idx;
        } else if (s.key == target.id) {
          for (const auto& existing : s.refs) {
            if (
              existing.owner.id == ref.owner.id &&
              existing.clear == ref.clear
            ) {
              return;
            }
          }
          s.refs.push_back(ref);
          return;
        }
        idx = (idx + 1) & mask_;
      }
    }

    /**
     * Eagerly clears every `EntityRef` pointing to `target` and removes
     * `target`'s slot.
     */
    void invalidate_all(Entity target, const WorldTableType& table) {
      if (!target.is_valid() || count_ == 0) [[unlikely]] return;

      usize idx = hash(target.id) & mask_;
      while (true) {
        Slot& s = slots_[idx];
        if (s.key == EMPTY) return;
        if (s.key == target.id) {
          for (const Entry& ref : s.refs) {
            ref.clear(table, ref.owner);
          }
          s.refs.clear();
          s.key = TOMBSTONE;
          --count_;
          ++tombstones_;
          return;
        }
        idx = (idx + 1) & mask_;
      }
    }

  private:
    static constexpr usize EMPTY = static_cast<usize>(-1);
    static constexpr usize TOMBSTONE = static_cast<usize>(-2);

    struct Slot {
      usize key = EMPTY;
      RefList refs;
    };

    [[nodiscard]] static constexpr usize hash(usize x) noexcept {
      x ^= x >> 30;
      x *= 0xbf58476d1ce4e5b9ull;
      x ^= x >> 27;
      x *= 0x94d049bb133111ebull;
      x ^= x >> 31;
      return x;
    }

    NO_INLINE void resize(usize new_cap) {
      eastl::vector<Slot> old = eastl::move(slots_);
      slots_.clear();
      slots_.resize(new_cap);
      mask_ = new_cap - 1;
      count_ = 0;
      tombstones_ = 0;

      for (auto& s : old) {
        if (s.key != EMPTY && s.key != TOMBSTONE) {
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

} // export namespace ecs
