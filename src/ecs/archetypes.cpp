module;
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "EABase/eabase.h"
#include "EASTL/tuple.h"
#include "EASTL/vector.h"
#include "../core/macros.hpp"

/**
 * Structure-of-Arrays (SoA) component storage and archetype table definitions.
 */
export module archetypes;
import aliases;
import entities;
import generics;

using namespace gen;

export namespace ecs {

  /** Maps `eastl::tuple<Ts...>` to `eastl::tuple<eastl::vector<Ts>...>`. */
  template <typename Tuple>
  struct TupleToVectors;

  template <typename... Ts>
  struct TupleToVectors<eastl::tuple<Ts...>> {
    using type = eastl::tuple<eastl::vector<Ts>...>;
  };

  /** Zero-overhead EBO storage pack for `Archetype` (avoids `eastl::tuple` padding empty tag columns). */
  template <typename... Ts>
  struct ArchetypeStorage {};

  template <typename First, typename... Rest>
  struct ArchetypeStorage<First, Rest...> : private First, private ArchetypeStorage<Rest...> {
    template <typename T>
    constexpr T& get() noexcept {
      if constexpr (std::is_same_v<T, First>) {
        return static_cast<First&>(*this);
      } else {
        return ArchetypeStorage<Rest...>::template get<T>();
      }
    }
  };

  /** Maps `eastl::tuple<Ts...>` to `eastl::tuple<Ts*...>`. */
  template <typename Tuple>
  struct TupleToPtrs;

  template <typename... Ts>
  struct TupleToPtrs<eastl::tuple<Ts...>> {
    using type = eastl::tuple<Ts*...>;
  };

  template <typename T, bool IsEmpty = (FieldCount<T>::value == 0)>
  struct ComponentStorage;

  /**
   * Decomposes an aggregate component `T` into parallel SoA field vectors
   * and exposes zero-copy reference views over individual rows.
   */
  template <typename T>
  struct ComponentStorage<T, false> {
    using Traits = AggregateTraits<T>;
    using Ref = typename Traits::Ref;
    using Columns = typename TupleToVectors<typename Traits::ValueTuple>::type;
    using Span = typename TupleToPtrs<typename Traits::ValueTuple>::type;

    Columns columns;

    void push_back(T val);
    void reserve(usize capacity);
    void swap_and_pop(usize index);
    Span span();
    Ref get(usize i);

    /** Unpacks a `Span` directly into `fn(ptrs...)` without stripping `__restrict`. */
    template <typename Fn>
    EA_FORCE_INLINE static decltype(auto) with_ptrs(Span s, Fn&& fn);

    /**
     * Builds a row reference at index `i` from raw field pointers:
     * - 1 field: direct `Field&`
     * - N fields: `eastl::tuple<Fields&...>` via `eastl::tie`
     */
    template <typename... Ptrs>
    EA_FORCE_INLINE static Ref make_ref(uint32_t i, Ptrs* __restrict... ptrs) noexcept;
  };


  /**
   * Zero-width specialization for 0-field tag components (e.g., `DebugMarker`).
   */
  template <typename T>
  struct ComponentStorage<T, true> {
    using Traits = AggregateTraits<T>;
    using Ref = typename Traits::Ref;
    using Columns = eastl::tuple<>;
    using Span = eastl::tuple<>;

    EA_FORCE_INLINE void push_back(T) noexcept {}
    EA_FORCE_INLINE void reserve(usize capacity) noexcept {}
    EA_FORCE_INLINE void swap_and_pop(usize) noexcept {}
    EA_FORCE_INLINE Span span() const noexcept { return {}; }
    EA_FORCE_INLINE Ref get(usize) const noexcept { return T{}; }

    template <typename Fn>
    EA_FORCE_INLINE static decltype(auto) with_ptrs(Span, Fn&& fn) {
      return std::forward<Fn>(fn)();
    }

    EA_FORCE_INLINE static Ref make_ref(uint32_t) noexcept {
      return T{};
    }
  };

  /** Row view type for component `T` (`T` by value for 0-field tags, `Field&` for 1-field, `eastl::tuple<Fields&...>` otherwise). */
  template <typename T>
  using Ref = typename ComponentStorage<T>::Ref;

  /**
   * Contiguous SoA table storing all entities that share the component signature `Cs...`.
   */
  template <typename... Cs>
  struct Archetype {
    using Components = List<Cs...>;
    ArchetypeStorage<eastl::vector<Entity>, ComponentStorage<Cs>...> data;
    usize count = 0;

    template <typename T>
    ComponentStorage<T>& get_row() { return data.template get<ComponentStorage<T>>(); }

    eastl::vector<Entity>& get_entities() { return data.template get<eastl::vector<Entity>>(); }
    void spawn(Entity id, Cs... components);
    void reserve(usize capacity);

    /**
     * Removes `row` in O(1) via swap-and-pop across all columns, returning the
     * `Entity` that was moved into `row` so its registry location can be updated.
     */
    Entity swap_and_pop(usize row);
  };

  /**
   * Deduplicates the `Components` type lists of `EntityTypes...` into a unique
   * `List` of archetype signatures at compile time.
   */
  template <typename... EntityTypes>
  struct ArchetypeBuilder;

  template <typename Last>
  struct ArchetypeBuilder<Last> {
    using type = List<typename Last::Components>;
  };

  template <typename First, typename... Rest>
  struct ArchetypeBuilder<First, Rest...> {
    using type = typename AppendUnique<
      typename ArchetypeBuilder<Rest...>::type,
      typename First::Components
    >::type;
  };

  // --- ComponentStorage Implementation ---

  template <typename T>
  void ComponentStorage<T, false>::reserve(usize capacity) {
    eastl::apply([capacity](auto&... cols) {
      (cols.reserve(capacity), ...);
    }, columns);
  }

  template <typename T>
  void ComponentStorage<T, false>::push_back(T val) {
    auto field_refs = Traits::to_tuple(val);
    eastl::apply([&](auto&... cols) {
      eastl::apply([&](auto&... fields) {
        (cols.push_back(std::move(fields)), ...);
      }, field_refs);
    }, columns);
  }

  template <typename T>
  void ComponentStorage<T, false>::swap_and_pop(usize index) {
    eastl::apply([index](auto&... cols) {
      auto pop_col = [index](auto& col) {
        const usize last = col.size() - 1;
        if (index != last) {
          col[index] = std::move(col[last]);
        }
        col.pop_back();
      };
      (pop_col(cols), ...);
    }, columns);
  }

  template <typename T>
  typename ComponentStorage<T, false>::Span ComponentStorage<T, false>::span() {
    return eastl::apply([](auto&... cols) {
      return eastl::make_tuple(cols.data()...);
    }, columns);
  }

  template <typename T>
  typename ComponentStorage<T, false>::Ref ComponentStorage<T, false>::get(usize i) {
    return [&]<usize... Is>(std::index_sequence<Is...>) -> Ref {
      return make_ref(static_cast<uint32_t>(i), eastl::get<Is>(columns).data()...);
    }(std::make_index_sequence<eastl::tuple_size_v<Columns>>{});
  }

  template <typename T>
  template <typename Fn>
  EA_FORCE_INLINE decltype(auto) ComponentStorage<T, false>::with_ptrs(Span s, Fn&& fn) {
    return eastl::apply([&](auto* __restrict... ptrs) LAMBDA_FORCE_INLINE -> decltype(auto) {
      return std::forward<Fn>(fn)(ptrs...);
    }, s);
  }

  template <typename T>
  template <typename... Ptrs>
  EA_FORCE_INLINE typename ComponentStorage<T, false>::Ref ComponentStorage<T, false>::make_ref(uint32_t i, Ptrs* __restrict... ptrs) noexcept {
    if constexpr (std::is_lvalue_reference_v<Ref>) {
      return (ptrs[i], ...);
    } else {
      return eastl::tie(ptrs[i]...);
    }
  }

  // --- Archetype Implementation ---

  template <typename... Cs>
  void Archetype<Cs...>::reserve(usize capacity) {
    get_entities().reserve(capacity);
    (get_row<Cs>().reserve(capacity), ...);
  }


  template <typename... Cs>
  void Archetype<Cs...>::spawn(Entity id, Cs... components) {
    get_entities().push_back(id);
    (get_row<Cs>().push_back(components), ...);
    ++count;
  }

  template <typename... Cs>
  Entity Archetype<Cs...>::swap_and_pop(usize row) {
    auto& entities = get_entities();
    const usize last = count - 1;
    Entity moved_entity = entities[last];

    if (row != last) {
      entities[row] = moved_entity;
    }
    entities.pop_back();

    (get_row<Cs>().swap_and_pop(row), ...);
    --count;
    return moved_entity;
  }

} // namespace ecs
