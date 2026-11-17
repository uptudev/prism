module;
#include <EABase/eabase.h>
#include <EASTL/functional.h>
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>
export module system;
import entities;
export namespace ecs {
  template<typename... QueryCs>
  class System {
  public:
    using ProcFn = eastl::function<void(Entity, QueryCs&...)>;
    constexpr System() = default;

    template <typename Fn>
      requires (!eastl::is_same_v<eastl::remove_cvref_t<Fn>, System>)
    explicit System(Fn&& procedure) {
      using DecayedFn = eastl::remove_cvref_t<Fn>;
      if constexpr (eastl::is_invocable_v<DecayedFn&, Entity, QueryCs&...>) {
        // Callable already expects (Entity, QueryCs&...) — bind directly
        procedure_ = eastl::forward<Fn>(procedure);
      } else {
        // Callable expects (QueryCs&...) — wrap and discard Entity
        procedure_ = [proc = eastl::forward<Fn>(procedure)](Entity, QueryCs&... cs) mutable {
          proc(cs...);
        };
      }
    }

    template <typename WorldType>
    EA_FORCE_INLINE void run(WorldType& world) const {
      if (procedure_) world.template view<QueryCs...>().each(procedure_);
    }

    template <typename WorldType>
    EA_FORCE_INLINE void run_parallel(WorldType& world) const {
      if (procedure_) world.template view<QueryCs...>().par_each(procedure_);
    }

  private:
    ProcFn procedure_ = nullptr;
  };

  namespace detail {
    template <typename Fn, typename... Cs>
    auto make_system_impl(Fn&& fn, void(*)(Entity, Cs&...)) {
      return System<eastl::remove_cvref_t<Cs>...>(eastl::forward<Fn>(fn));
    }

    template <typename Fn, typename ClassType, typename... Cs>
    auto make_system_impl(Fn&& fn, void(ClassType::*)(Entity, Cs&...) const) {
      return System<eastl::remove_cvref_t<Cs>...>(eastl::forward<Fn>(fn));
    }

    template <typename Fn, typename ClassType, typename... Cs>
    auto make_system_impl(Fn&& fn, void(ClassType::*)(Entity, Cs&...)) {
      return System<eastl::remove_cvref_t<Cs>...>(eastl::forward<Fn>(fn));
    }

    template <typename Fn, typename... Cs>
    auto make_system_impl(Fn&& fn, void(*)(Cs&...)) {
      return System<eastl::remove_cvref_t<Cs>...>(eastl::forward<Fn>(fn));
    }

    template <typename Fn, typename ClassType, typename... Cs>
    auto make_system_impl(Fn&& fn, void(ClassType::*)(Cs&...) const) {
      return System<eastl::remove_cvref_t<Cs>...>(eastl::forward<Fn>(fn));
    }

    template <typename Fn, typename ClassType, typename... Cs>
    auto make_system_impl(Fn&& fn, void(ClassType::*)(Cs&...)) {
      return System<eastl::remove_cvref_t<Cs>...>(eastl::forward<Fn>(fn));
    }
  } // namespace detail

  template <typename... Cs>
  auto make_system(void(*fn)(Entity, Cs&...)) {
    return System<eastl::remove_cvref_t<Cs>...>(fn);
  }

  template <typename... Cs>
  auto make_system(void(*fn)(Cs&...)) {
    return System<eastl::remove_cvref_t<Cs>...>(fn);
  }

  template <typename Fn>
  auto make_system(Fn&& fn) {
    using RawFn = eastl::remove_cvref_t<Fn>;
    return detail::make_system_impl(eastl::forward<Fn>(fn), &RawFn::operator());
  }} // namespace ecs
