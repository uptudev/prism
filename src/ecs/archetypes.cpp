module;
#include <cstddef>
#include <tuple>

#include "EABase/eabase.h"
#include "EASTL/tuple.h"
#include "EASTL/vector.h"

#if defined(_MSC_VER)
  #define LAMBDA_FORCE_INLINE [[msvc::forceinline]]
#elif defined(__GNUC__) || defined(__clang__)
  #define LAMBDA_FORCE_INLINE [[gnu::always_inline]]
#else
  #define LAMBDA_FORCE_INLINE
#endif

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

  /** Maps `eastl::tuple<Ts...>` to `eastl::tuple<Ts*...>`. */
  template <typename Tuple>
  struct TupleToPtrs;

  template <typename... Ts>
  struct TupleToPtrs<eastl::tuple<Ts...>> {
    using type = eastl::tuple<Ts*...>;
  };

  /**
   * Decomposes an aggregate component `T` into parallel SoA field vectors
   * and exposes zero-copy reference views over individual rows.
   */
  template <typename T>
  struct ComponentStorage {
    using Traits = AggregateTraits<T>;
    using Ref = typename Traits::Ref;
    using Columns = typename TupleToVectors<typename Traits::ValueTuple>::type;
    using Span = typename TupleToPtrs<typename Traits::ValueTuple>::type;

    Columns columns;

    void push_back(T val) {
      if constexpr (FieldCount<T>::value > 0) {
        auto field_refs = Traits::to_tuple(val);
        eastl::apply([&](auto&... cols) {
          std::apply([&](auto&... fields) {
            (cols.push_back(std::move(fields)), ...);
          }, field_refs);
        }, columns);
      }
    }

    /** Removes row `index` in O(1) by overwriting it with the final element. */
    void swap_and_pop(usize index) {
      if constexpr (FieldCount<T>::value > 0) {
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
    }

    /** Returns a tuple of raw pointers to each field column's data. */
    Span span() {
      return eastl::apply([](auto&... cols) {
        return eastl::make_tuple(cols.data()...);
      }, columns);
    }

    /** Returns a row reference (`Ref`) for entity row `i`. */
    Ref get(usize i) {
      return [&]<usize... Is>(std::index_sequence<Is...>) -> Ref {
        return make_ref(static_cast<uint32_t>(i), eastl::get<Is>(columns).data()...);
      }(std::make_index_sequence<eastl::tuple_size_v<Columns>>{});
    }

    /** Unpacks a `Span` directly into `fn(ptrs...)` without stripping `__restrict`. */
    template <typename Fn>
    EA_FORCE_INLINE static decltype(auto) with_ptrs(Span s, Fn&& fn) {
      return eastl::apply([&](auto* __restrict... ptrs) LAMBDA_FORCE_INLINE -> decltype(auto) {
        return std::forward<Fn>(fn)(ptrs...);
      }, s);
    }

    /**
     * Builds a row reference at index `i` from raw field pointers:
     * - 0 fields (tag): shared dummy `T&`
     * - 1 field: direct `Field&`
     * - N fields: `std::tuple<Fields&...>` via `std::tie`
     */
    template <typename... Ptrs>
    EA_FORCE_INLINE static Ref make_ref(uint32_t i, Ptrs* __restrict... ptrs) noexcept {
      if constexpr (FieldCount<T>::value == 0) {
        static T dummy{};
        return dummy;
      } else if constexpr (std::is_lvalue_reference_v<Ref>) {
        return (ptrs[i], ...);
      } else {
        return std::tie(ptrs[i]...);
      }
    }
  };

  /** Row view type for component `T` (`T&` for 0-field tags, `Field&` for 1-field, `std::tuple<Fields&...>` otherwise). */
  template <typename T>
  using Ref = typename ComponentStorage<T>::Ref;

  /**
   * Contiguous SoA table storing all entities that share the component signature `Cs...`.
   */
  template <typename... Cs>
  struct Archetype {
    using Components = List<Cs...>;
    eastl::tuple<eastl::vector<Entity>, ComponentStorage<Cs>...> data;
    usize count = 0;

    /** Returns the SoA `ComponentStorage<T>` column group for component `T`. */
    template <typename T> ComponentStorage<T>& get_row();

    /** Returns the parallel vector of `Entity` IDs owning each row. */
    eastl::vector<Entity> &get_entities();

    /** Appends a new entity and its components to the end of the table. */
    void spawn(Entity, Cs...);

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

  template <typename... Cs>
  template <typename T>
  ComponentStorage<T>& Archetype<Cs...>::get_row() {
    return eastl::get<ComponentStorage<T>>(data);
  }

  template <typename... Cs>
  eastl::vector<Entity> &Archetype<Cs...>::get_entities() {
    return eastl::get<eastl::vector<Entity>>(data);
  }

  template <typename... Cs>
  void Archetype<Cs...>::spawn(Entity id, Cs... components) {
    get_entities().push_back(id);
    (get_row<Cs>().push_back(components), ...);
    ++count;
  }

  template <typename... Cs> Entity Archetype<Cs...>::swap_and_pop(usize row) {
    auto &entities = get_entities();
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
