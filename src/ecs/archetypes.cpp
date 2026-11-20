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

    Span span() {
      return eastl::apply([](auto&... cols) {
        return eastl::make_tuple(cols.data()...);
      }, columns);
    }

    Ref get(usize i) {
      return [&]<usize... Is>(std::index_sequence<Is...>) -> Ref {
        return make_ref(i, eastl::get<Is>(columns).data()...);
      }(std::make_index_sequence<eastl::tuple_size_v<Columns>>{});
    }

    template <typename Fn>
    static EA_FORCE_INLINE decltype(auto) with_ptrs(Span s, Fn&& fn) {
      return eastl::apply([&](auto* __restrict... ptrs) -> decltype(auto) {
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
    Entity swap_and_pop(usize row);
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
