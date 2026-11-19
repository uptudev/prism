// c++ templating hurts me
module;
#include <tuple>
#include <EASTL/tuple.h>
#include <type_traits>
export module generics;
import aliases;

export namespace gen {
  /**
   * List
   *
   * This is a generic dataless wrapper to store a list of types.
   * It is used at comptime to aggregate types together for Archetypal
   * data formatting
   */
  template <typename... Ts>
  struct List {};

  /**
   * Contains
   *
   * Checks to see if a List contains a specific Type. Used to determine
   * whether an Archetype contains a Component, etc.
   */
  template <typename T, typename List>
  struct Contains;
  template <typename T, typename... Ts>
  struct Contains
    <T, List<Ts...>>
  : std::disjunction<std::is_same<T, Ts>...> {};

  /**
   * HasAllComponents<List, QueryCs...>
   *
   * Returns true if the List `List` contains all types in `QueryTs`
   */
  template <typename List, typename... QueryTs>
  constexpr bool HasAllComponents = (Contains<QueryTs, List>::value && ...);

  /**
   * AppendUnique<List, T>
   *
   * Adds a type `T` to the List `List` if it isn't already in the
   * List
   */
  template <typename List, typename T>
  struct AppendUnique;
  template <typename... Ts, typename T>
  struct AppendUnique<List<Ts...>, T> {
    using type = std::conditional_t<
      (std::is_same_v<T, Ts> || ...),
      List<Ts...>,
      List<Ts..., T>>;
  };

  // Count aggregate fields at compile time (supports up to 8 fields; trivial to extend)
  struct AnyField {
    template <typename T> operator T() const;
  };

  template <typename T, typename = void, typename... Args>
  struct FieldCount : std::integral_constant<usize, sizeof...(Args) - 1> {};

  template <typename T, typename... Args>
  struct FieldCount<T, std::void_t<decltype(T{Args{}...})>, Args...>
  : FieldCount<T, void, Args..., AnyField> {};

  // Decompose aggregate T into a tuple of field types (or references)
  template <typename T, usize N = FieldCount<std::remove_cvref_t<T>>::value>
  struct AggregateTraits;

  template <typename T>
  struct AggregateTraits<T, 0> {
    static constexpr auto to_tuple(T&) { return std::tuple<>{}; }
    using ValueTuple = eastl::tuple<>;
    using Ref = T&;
  };

  template <typename T>
  struct AggregateTraits<T, 1> {
    static constexpr auto to_tuple(T& v) { auto& [a] = v; return std::tie(a); }
    using ValueTuple = decltype([] { T v{}; auto& [a] = v; return eastl::make_tuple(a); }());
    using Ref = T&; // Single-field components (e.g. Health, Damage) pass directly as T&
  };

  template <typename T>
  struct AggregateTraits<T, 2> {
    static constexpr auto to_tuple(T& v) { auto& [a, b] = v; return std::tie(a, b); }
    using ValueTuple = decltype([] { T v{}; auto& [a, b] = v; return eastl::make_tuple(a, b); }());
    using Ref = decltype(to_tuple(std::declval<T&>())); // eastl::tuple<F0&, F1&>
  };

  template <typename T>
  struct AggregateTraits<T, 3> {
    static constexpr auto to_tuple(T& v) { auto& [a, b, c] = v; return std::tie(a, b, c); }
    using ValueTuple = decltype([] { T v{}; auto& [a, b, c] = v; return eastl::make_tuple(a, b, c); }());
    using Ref = decltype(to_tuple(std::declval<T&>())); // eastl::tuple<F0&, F1&, F2&>
  };

  template <typename T>
  struct AggregateTraits<T, 4> {
    static constexpr auto to_tuple(T& v) { auto& [a, b, c, d] = v; return std::tie(a, b, c, d); }
    using ValueTuple = decltype([] { T v{}; auto& [a, b, c, d] = v; return eastl::make_tuple(a, b, c, d); }());
    using Ref = decltype(to_tuple(std::declval<T&>())); // eastl::tuple<F0&, F1&, F2&, F3&>
  };

} // export namespace gen
