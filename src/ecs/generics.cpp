// c++ templating hurts me
module;
#include <type_traits>
export module generics;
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
} // export namespace gen
