module;
#include "EABase/config/eacompilertraits.h"
#include <EASTL/tuple.h>
#include <type_traits>
#include <string_view>

/**
 * Compile-time type list utilities and aggregate field reflection traits.
 */
export module generics;
import aliases;

export namespace gen {

  template <typename T>
  consteval std::string_view type_name() noexcept {
#if defined(__clang__) || defined(__GNUC__)
    constexpr std::string_view sig = __PRETTY_FUNCTION__;
    constexpr std::string_view prefix = "T = ";
    const std::size_t start = sig.find(prefix) + prefix.size();
    const std::size_t end = sig.find_last_of(']');
    return sig.substr(start, end - start);
#elif defined(_MSC_VER)
    constexpr std::string_view sig = __FUNCSIG__;
    constexpr std::string_view prefix = "type_name<";
    const std::size_t start = sig.find(prefix) + prefix.size();
    const std::size_t end = sig.find_last_of('>');
    return sig.substr(start, end - start);
#else
    return "UnknownSystem";
#endif
  }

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
   * Supports up to 16 fields via structured bindings; 0- and 1-field types pass directly as `T&`.
   *
   * If you're trying to fit over 32 fields in a component, may god have mercy on your soul...
   * (just patch this up to the number needed)
   */
  template <typename T, usize N = FieldCount<std::remove_cvref_t<T>>::value>
  struct AggregateTraits {
    static_assert(N <= 32, "AggregateTraits supports up to 16 fields; split into multiple components.");
  };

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
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1] = v; return eastl::tie(f0, f1); }
    using Ref = decltype(to_tuple(std::declval<T&>())); // eastl::tuple<F0&, F1&>
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 3> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2] = v; return eastl::tie(f0, f1, f2); }
    using Ref = decltype(to_tuple(std::declval<T&>())); // eastl::tuple<F0&, F1&, F2&>
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 4> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3] = v; return eastl::tie(f0, f1, f2, f3); }
    using Ref = decltype(to_tuple(std::declval<T&>())); // eastl::tuple<F0&, F1&, F2&, F3&>
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 5> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4] = v; return eastl::tie(f0, f1, f2, f3, f4); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 6> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5] = v; return eastl::tie(f0, f1, f2, f3, f4, f5); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 7> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 8> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 9> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 10> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 11> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 12> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 13> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 14> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 15> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 16> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 17> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 18> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 19> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 20> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 21> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 22> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 23> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 24> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 25> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 26> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 27> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 28> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 29> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 30> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 31> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29, f30] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29, f30); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 32> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept { auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29, f30, f31] = v; return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29, f30, f31); }
    using Ref = decltype(to_tuple(std::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

} // export namespace gen
