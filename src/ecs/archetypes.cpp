module;
#include <cstddef>
#include <tuple>
#include "EASTL/tuple.h"
#include "EASTL/vector.h"

export module archetypes;
import aliases;
import entities;
import generics;

using namespace gen;

export namespace ecs {

  template <typename Tuple>
  struct TupleToVectors;

  template <typename... Ts>
  struct TupleToVectors<eastl::tuple<Ts...>> {
    using type = eastl::tuple<eastl::vector<Ts>...>;
  };

  template <typename Tuple>
  struct TupleToRestrictedPtrs;

  template <typename... Ts>
  struct TupleToRestrictedPtrs<eastl::tuple<Ts...>> {
    using type = eastl::tuple<Ts* __restrict...>;
  };

  template <typename T>
  struct ComponentStorage {
    using Traits = AggregateTraits<T>;
    using Ref = typename Traits::Ref;
    using Columns = typename TupleToVectors<typename Traits::ValueTuple>::type;
    using Span = typename TupleToRestrictedPtrs<typename Traits::ValueTuple>::type;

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

    Span span() {
      return eastl::apply([](auto&... cols) {
        return eastl::make_tuple(cols.data()...);
      }, columns);
    }

    static Ref at(Span s, usize i) {
      if constexpr (FieldCount<T>::value == 0) {
        static T dummy{};
        return dummy;
      } else if constexpr (std::is_lvalue_reference_v<Ref>) {
        return eastl::get<0>(s)[i];
      } else {
        return eastl::apply([i](auto* __restrict... ptrs) {
          return std::tie(ptrs[i]...);
        }, s);
      }
    }

    Ref get(usize i) { return at(span(), i); }

    template <typename Fn>
    static EA_FORCE_INLINE decltype(auto) with_ptrs(Span s, Fn&& fn) {
      return eastl::apply([&](auto* __restrict... ptrs) {
        return fn(ptrs...);
      }, s);
    }

    template <typename... Ptrs>
    static EA_FORCE_INLINE Ref make_ref(usize i, Ptrs* __restrict... ptrs) {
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

  template <typename T>
  using Ref = typename ComponentStorage<T>::Ref;

  /**
   * Archetype
   *
   * An abstraction over groups of entities that share the same Component
   * signature.
   */
  template <typename... Cs>
  struct Archetype {
    using Components = List<Cs...>;
    eastl::tuple<eastl::vector<Entity>, ComponentStorage<Cs>...> data;
    usize count = 0;

    template <typename T> ComponentStorage<T>& get_row();
    eastl::vector<Entity> &get_entities();
    void spawn(Entity, Cs...);
  };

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

  /**
   * std::vector<T>& get_row()
   *
   * returns a reference to the data for a given component within the
   * Archetype, as a vector indexable by entity ID.
   */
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
} // namespace ecs
