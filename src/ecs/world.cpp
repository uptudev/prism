module;
#include "EASTL/tuple.h"
#include "EASTL/vector.h"
#include <type_traits>
#include <utility>

export module world;
import aliases;
import entities;
import generics;
import archetypes;

int main();

export namespace ecs {

  template <typename WorldType, typename... QueryCs>
  class View;

  template <typename... Archetypes>
  class World {
  public:
    static constexpr World create() {
      return World();
    }

    template <typename EntityType, typename... Cs> void spawn(Cs &&...);
    constexpr EntityRegistry& entity_registry() { return ent_registry_; }

    template <typename... QueryCs>
    auto view() {
      return View<World<Archetypes...>, QueryCs...>(*this);
    }

    template <typename WorldType, typename... QueryCs>
    friend class View;
    friend int ::main();

    constexpr usize get_archetype_count() {
      return eastl::tuple_size<decltype(archetypes_)>::value;
    };

  private:
    constexpr explicit World() = default;
    eastl::tuple<Archetypes...> archetypes_;
    EntityRegistry ent_registry_;
  };
  template <typename... Archetypes>
  template <typename EntityType, typename... Cs>
  void World<Archetypes...>::spawn(Cs &&...components) {
    eastl::apply([&](auto &...archs) {
      bool spawned = false;

      auto try_spawn = [&](auto &arch) {
        using ArchSig = typename std::decay_t<decltype(arch)>::Signature;
        using TargetSig = typename EntityType::Signature;

        if constexpr (std::is_same_v<ArchSig, TargetSig>) {

          Entity e = entity_registry().next();
          arch.spawn(e, std::forward<Cs>(components)...);
          spawned = true;
        }
      };

      (try_spawn(archs), ...);
    }, archetypes_);
  };

  template <typename WorldType, typename... QueryCs>
  class View {
    WorldType& world_;

    template <typename Arch, typename Fn>
    void iterate_archetype(Arch& arch, Fn&& fn) {
      if constexpr (gen::HasAllComponents<typename Arch::Signature, QueryCs...>) {
        auto& entities = arch.get_entities();

        auto columns = eastl::tie(arch.template get_row<QueryCs>()...);
        const usize n = arch.count;

        for (usize i = 0; i < n; ++i) {
          fn(entities[i], eastl::get<eastl::vector<QueryCs>&>(columns)[i]...);
        }
      }
    }

  public:
    explicit View(WorldType& w) : world_(w) {}

    template <typename Fn>
    void each(Fn&& fn) {
      eastl::apply([&](auto&... archs) {
        (iterate_archetype(archs, std::forward<Fn>(fn)), ...);
      }, world_.archetypes_);
    }
  };

  template <typename TList>
  struct TypeListToArchetype;

  template <typename... Cs>
  struct TypeListToArchetype<gen::TypeList<Cs...>> {
    using type = Archetype<Cs...>;
  };

  template <typename ArchetypeList>
  struct WorldFromList;

  template <typename... Archetypes>
  struct WorldFromList<gen::TypeList<Archetypes...>> {
    using type = World<typename TypeListToArchetype<Archetypes>::type...>;
  };
}
