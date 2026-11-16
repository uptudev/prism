module;
#include <cstddef>
#include "EASTL/tuple.h"
#include "EASTL/vector.h"
export module archetypes;
import entities;
import generics;
namespace {
  using usize = std::size_t;
} // namespace
export namespace ecs {
  /**
   * Archetype
   *
   * An abstraction over groups of entities that share the same Component
   * signature.
   */
  template <typename... Cs>
  struct Archetype {
    using Signature = gen::TypeList<Cs...>;
    eastl::tuple<eastl::vector<Entity>, eastl::vector<Cs>...> data;
    usize count = 0;

    template <typename T> eastl::vector<T> &get_row();
    eastl::vector<Entity> &get_entities();
    void spawn(Entity, Cs...);
  };

  template <typename... EntityTypes>
  struct ArchetypeBuilder;

  template <typename Last>
  struct ArchetypeBuilder<Last> {
    using type = gen::TypeList<typename Last::Signature>;
  };

  template <typename First, typename... Rest>
  struct ArchetypeBuilder<First, Rest...> {
    using type = typename gen::AppendUnique<
      typename ArchetypeBuilder<Rest...>::type,
      typename First::Signature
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
  eastl::vector<T>& Archetype<Cs...>::get_row() {
    return eastl::get<eastl::vector<T>>(data);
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
