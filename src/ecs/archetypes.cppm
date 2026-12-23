module;
#include <cstddef>
#include <cstdint>

#include <EABase/eabase.h>
#include <EASTL/tuple.h>
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>
#include <EASTL/vector.h>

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

  /// Maps `eastl::tuple<Ts...>` to `eastl::tuple<eastl::vector<Ts>...>`.
  template <typename Tuple>
  struct TupleToVectors;

  template <typename... Ts>
  struct TupleToVectors<eastl::tuple<Ts...>> {
    using type = eastl::tuple<eastl::vector<Ts>...>;
  };

  /**
   * Zero-overhead EBO storage pack for `Archetype` (avoids `eastl::tuple`
   * padding empty tag columns).
   */
  template <typename... Ts>
  struct ArchetypeStorage {};

  template <typename First, typename... Rest>
  struct ArchetypeStorage<First, Rest...>
    : private First, private ArchetypeStorage<Rest...> {
    template <typename T>
    [[nodiscard]] constexpr T& get() noexcept {
      if constexpr (eastl::is_same_v<T, First>) {
        return static_cast<First&>(*this);
      } else {
        return ArchetypeStorage<Rest...>::template get<T>();
      }
    }
  };

  /// Maps `eastl::tuple<Ts...>` to `eastl::tuple<Ts*...>`.
  template <typename Tuple>
  struct TupleToPtrs;

  template <typename... Ts>
  struct TupleToPtrs<eastl::tuple<Ts...>> {
    using type = eastl::tuple<Ts*...>;
  };

  /// Concept satisfied by 0-field tag components.
  template <typename T>
  concept TagComponent =
    ReflectableAggregate<T> && (FieldCount<eastl::remove_cvref_t<T>>::value == 0);

  /// Concept satisfied by non-empty SoA data components.
  template <typename T>
  concept DataComponent =
    ReflectableAggregate<T> && (FieldCount<eastl::remove_cvref_t<T>>::value > 0);

  /// Concept satisfied by any valid ECS component (tag or data aggregate).
  template <typename T>
  concept Component = ReflectableAggregate<T>;

  /// Concept satisfied by entity types exposing a `Components` `gen::List`.
  template <typename T>
  concept EntitySchema = requires {
    typename T::Components;
  };

  template <Component T>
  struct ComponentStorage;

  /**
   * Decomposes an aggregate component `T` into parallel SoA field vectors
   * and exposes zero-copy reference views over individual rows.
   */
  template <DataComponent T>
  struct ComponentStorage<T> {
    using Traits = AggregateTraits<T>;
    using Ref = typename Traits::Ref;
    using Columns = typename TupleToVectors<typename Traits::ValueTuple>::type;
    using Span = typename TupleToPtrs<typename Traits::ValueTuple>::type;

    Columns columns;

    void push_back(T val);
    void reserve(usize capacity);
    void swap_and_pop(usize index);
    [[nodiscard]] Span span() noexcept;
    [[nodiscard]] Ref get(usize i);

    /// Unpacks a `Span` directly into `fn(ptrs...)` keeping `__restrict`.
    template <typename Fn>
    EA_FORCE_INLINE static decltype(auto) with_ptrs(Span s, Fn&& fn);

    /**
     * Builds a row reference at index `i` from raw field pointers:
     * - 1 field: direct `Field&`
     * - N fields: `eastl::tuple<Fields&...>` via `eastl::tie`
     */
    template <typename... Ptrs>
    [[nodiscard]] EA_FORCE_INLINE static Ref make_ref(
      uint32_t i,
      Ptrs* __restrict... ptrs
    ) noexcept;
  };

  /// Zero-width specialization for 0-field tag components.
  template <TagComponent T>
  struct ComponentStorage<T> {
    using Traits = AggregateTraits<T>;
    using Ref = typename Traits::Ref;
    using Columns = eastl::tuple<>;
    using Span = eastl::tuple<>;

    EA_FORCE_INLINE void push_back(T) noexcept {}
    EA_FORCE_INLINE void reserve(usize) noexcept {}
    EA_FORCE_INLINE void swap_and_pop(usize) noexcept {}
    [[nodiscard]] EA_FORCE_INLINE Span span() const noexcept { return {}; }
    [[nodiscard]] EA_FORCE_INLINE Ref get(usize) const noexcept { return T{}; }

    template <typename Fn>
    EA_FORCE_INLINE static decltype(auto) with_ptrs(Span, Fn&& fn) {
      return eastl::forward<Fn>(fn)();
    }

    [[nodiscard]] EA_FORCE_INLINE static Ref make_ref(uint32_t) noexcept {
      return T{};
    }
  };

  /**
   * Row view type for component `T` (`T` by value for 0-field tags, `Field&`
   * for 1-field, `eastl::tuple<Fields&...>` otherwise).
   */
  template <Component T>
  using Ref = typename ComponentStorage<T>::Ref;

  /**
   * Contiguous SoA table storing all entities sharing signature `Cs...`.
   */
  template <Component... Cs>
  struct Archetype {
    using Components = List<Cs...>;
    ArchetypeStorage<eastl::vector<Entity>, ComponentStorage<Cs>...> data;
    usize count = 0;

    /// Returns mutable SoA column storage for component `T`.
    template <Component T>
    requires InList<T, Components>
    [[nodiscard]] ComponentStorage<T>& get_row() noexcept {
      return data.template get<ComponentStorage<T>>();
    }

    /// Returns mutable dense `Entity` ID vector for this archetype.
    [[nodiscard]] eastl::vector<Entity>& get_entities() noexcept {
      return data.template get<eastl::vector<Entity>>();
    }

    /// Appends a new entity row across all component columns.
    void spawn(Entity id, Cs... components);

    /// Pre-allocates column capacity for `capacity` entities.
    void reserve(usize capacity);

    /**
     * Removes `row` in O(1) via swap-and-pop across all columns, returning the
     * `Entity` moved into `row` so its registry location can be updated.
     */
    Entity swap_and_pop(usize row);
  };

  /**
   * Deduplicates the `Components` type lists of `EntityTypes...` into a unique
   * `List` of archetype signatures at compile time.
   */
  template <EntitySchema... EntityTypes>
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

  template <DataComponent T>
  void ComponentStorage<T>::reserve(usize capacity) {
    eastl::apply([capacity](auto&... cols) {
      (cols.reserve(capacity), ...);
    }, columns);
  }

  template <DataComponent T>
  void ComponentStorage<T>::push_back(T val) noexcept {
    auto field_refs = Traits::to_tuple(val);
    eastl::apply([&](auto&... cols) {
      eastl::apply([&](auto&... fields) {
        (cols.push_back(eastl::move(fields)), ...);
      }, field_refs);
    }, columns);
  }

  template <DataComponent T>
  void ComponentStorage<T>::swap_and_pop(usize index) {
    eastl::apply([index](auto&... cols) {
      auto pop_col = [index](auto& col) {
        const usize last = col.size() - 1;
        if (index != last) {
          col[index] = eastl::move(col[last]);
        }
        col.pop_back();
      };
      (pop_col(cols), ...);
    }, columns);
  }

  template <DataComponent T>
  typename ComponentStorage<T>::Span
  ComponentStorage<T>::span() noexcept {
    return eastl::apply([](auto&... cols) {
      return eastl::make_tuple(cols.data()...);
    }, columns);
  }

  template <DataComponent T>
  typename ComponentStorage<T>::Ref
  ComponentStorage<T>::get(usize i) {
    return [&]<usize... Is>(eastl::index_sequence<Is...>) -> Ref {
      return make_ref(
        static_cast<uint32_t>(i),
        eastl::get<Is>(columns).data()...
      );
    }(eastl::make_index_sequence<eastl::tuple_size_v<Columns>>{});
  }

  template <DataComponent T>
  template <typename Fn>
  EA_FORCE_INLINE decltype(auto) ComponentStorage<T>::with_ptrs(
    Span s,
    Fn&& fn
  ) {
    return eastl::apply(
      [&](auto* __restrict... ptrs) LAMBDA_FORCE_INLINE -> decltype(auto) {
        return eastl::forward<Fn>(fn)(ptrs...);
      },
      s
    );
  }

  template <DataComponent T>
  template <typename... Ptrs>
  EA_FORCE_INLINE typename ComponentStorage<T>::Ref
  ComponentStorage<T>::make_ref(
    uint32_t i,
    Ptrs* __restrict... ptrs
  ) noexcept {
    if constexpr (eastl::is_lvalue_reference_v<Ref>) {
      return (ptrs[i], ...);
    } else {
      return eastl::tie(ptrs[i]...);
    }
  }

  // --- Archetype Implementation ---

  template <Component... Cs>
  void Archetype<Cs...>::reserve(usize capacity) {
    get_entities().reserve(capacity);
    (get_row<Cs>().reserve(capacity), ...);
  }

  template <Component... Cs>
  void Archetype<Cs...>::spawn(Entity id, Cs... components) {
    get_entities().push_back(id);
    (get_row<Cs>().push_back(components), ...);
    ++count;
  }

  template <Component... Cs>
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

} // export namespace ecs
