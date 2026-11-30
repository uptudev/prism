module;
#include "EABase/config/eacompilertraits.h"
#include <EASTL/tuple.h>
#include <type_traits>

/**
 * Compile-time type list utilities and aggregate field reflection traits.
 */
export module generics;
import aliases;

export namespace gen {
  /**
   * Dataless compile-time type list used to represent component signatures and system groups.
   */
  template <typename... Ts>
  struct List {};

  /**
   * Evaluates to `true` if `List` contains `T`.
   */
  template <typename T, typename List>
  struct Contains;

  template <typename T, typename... Ts>
  struct Contains<T, List<Ts...>>
    : std::disjunction<std::is_same<T, Ts>...> {};

  /**
   * Evaluates to `true` if `List` contains every type in `QueryTs...`.
   */
  template <typename List, typename... QueryTs>
  constexpr bool HasAllComponents = (Contains<QueryTs, List>::value && ...);

  /**
   * Appends `T` to `List` unless `T` is already present.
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

  // Universal conversion placeholder used by `FieldCount` to probe brace-initialization arity
  struct AnyField {
    template <typename T>
    requires (!std::is_aggregate_v<std::remove_cvref_t<T>>) // prevents brace-elision into nested structs
    operator T() const;
  };

  /**
   * Computes the number of brace-initializable fields in aggregate `T` at compile time.
   */
  template <typename T, typename = void, typename... Args>
  struct FieldCount : std::integral_constant<usize, sizeof...(Args) - 1> {};

  template <typename T, typename... Args>
  struct FieldCount<T, std::void_t<decltype(T{Args{}...})>, Args...>
    : FieldCount<T, void, Args..., AnyField> {};

  template <typename Tuple>
  struct TupleRemoveRef;

  template <typename... Ts>
  struct TupleRemoveRef<eastl::tuple<Ts...>> {
    using type = eastl::tuple<std::remove_reference_t<Ts>...>;
  };

  /**
   * Reflects aggregate `T` into its SoA column types (`ValueTuple`) and row reference view (`Ref`).
   * Supports up to 4 fields via structured bindings; 0- and 1-field types pass directly as `T&`.
   */
  template <typename T, usize N = FieldCount<std::remove_cvref_t<T>>::value>
  struct AggregateTraits;

  template <typename T>
  struct AggregateTraits<T, 0> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T&) noexcept { return eastl::tuple<>{}; }
    using ValueTuple = eastl::tuple<>;
    using Ref = T;
  };

  template <typename T>
  struct AggregateTraits<T, 1> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { return eastl::tie(v); }
    using ValueTuple = eastl::tuple<T>;
    using Ref = T&; // single-field components pass directly as `Damage&`, `Health&`, etc.
  };

  template <typename T>
  struct AggregateTraits<T, 2> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [a, b] = v; return eastl::tie(a, b); }
    using Ref = decltype(to_tuple(std::declval<T&>())); // eastl::tuple<F0&, F1&>
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 3> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [a, b, c] = v; return eastl::tie(a, b, c); }
    using Ref = decltype(to_tuple(std::declval<T&>())); // eastl::tuple<F0&, F1&, F2&>
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 4> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [a, b, c, d] = v; return eastl::tie(a, b, c, d); }
    using Ref = decltype(to_tuple(std::declval<T&>())); // eastl::tuple<F0&, F1&, F2&, F3&>
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

} // export namespace gen
