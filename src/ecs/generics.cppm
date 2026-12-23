module;
#include <EABase/config/eacompilertraits.h>
#include <EASTL/string_view.h>
#include <EASTL/tuple.h>
#include <EASTL/type_traits.h>
#include <EASTL/utility.h>

/**
 * Compile-time type list utilities and aggregate field reflection traits.
 */
export module generics;
import aliases;

export namespace gen {

  /// Extracts the demangled compile-time type name of `T`.
  template <typename T>
  [[nodiscard]] consteval eastl::string_view type_name() noexcept {
    constexpr auto find_sub = [](
      eastl::string_view hay,
      eastl::string_view needle
    ) consteval noexcept -> usize {
      for (usize i = 0; i + needle.size() <= hay.size(); ++i) {
        bool match = true;
        for (usize j = 0; j < needle.size(); ++j) {
          if (hay[i + j] != needle[j]) {
            match = false;
            break;
          }
        }
        if (match) return i;
      }
      return hay.size();
    };

    constexpr auto rfind_char = [](
      eastl::string_view hay,
      char target
    ) consteval noexcept -> usize {
      for (usize i = hay.size(); i > 0; --i) {
        if (hay[i - 1] == target) return i - 1;
      }
      return hay.size();
    };

#if defined(__clang__) || defined(__GNUC__)
    constexpr eastl::string_view sig = __PRETTY_FUNCTION__;
    constexpr eastl::string_view prefix = "T = ";
    const usize start = find_sub(sig, prefix) + prefix.size();
    const usize end = rfind_char(sig, ']');
    return sig.substr(start, end - start);
#elif defined(_MSC_VER)
    constexpr eastl::string_view sig = __FUNCSIG__;
    constexpr eastl::string_view prefix = "type_name<";
    const usize start = find_sub(sig, prefix) + prefix.size();
    const usize end = rfind_char(sig, '>');
    return sig.substr(start, end - start);
#else
    return "UnknownSystem";
#endif
  }

  /**
   * Dataless compile-time type list used to represent component signatures and
   * system groups.
   */
  template <typename... Ts>
  struct List {};

  /// Concept satisfied when `T` is an element of `TypeList`.
  template <typename T, typename TypeList>
  concept InList = []<typename... Ts>(List<Ts...>) consteval {
    return (eastl::is_same_v<T, Ts> || ...);
  }(TypeList{});

  /// Concept satisfied when `TypeList` contains every type in `QueryTs...`.
  template <typename TypeList, typename... QueryTs>
  concept ContainsAll = (InList<QueryTs, TypeList> && ...);

  /// Appends `T` to `TypeList` unless `T` is already present.
  template <typename TypeList, typename T>
  struct AppendUnique;

  template <typename... Ts, typename T>
  struct AppendUnique<List<Ts...>, T> {
    using type = eastl::conditional_t<
      InList<T, List<Ts...>>,
      List<Ts...>,
      List<Ts..., T>
    >;
  };

  /// Concept satisfied by non-aggregate field types (prevents brace-elision).
  template <typename T>
  concept NonAggregateField = !eastl::is_aggregate_v<eastl::remove_cvref_t<T>>;

  // Universal conversion placeholder used by `FieldCount` to probe arity
  struct AnyField {
    template <NonAggregateField T>
    operator T() const;
  };

  /// Computes the number of brace-initializable fields in aggregate `T`.
  template <typename T, typename = void, typename... Args>
  struct FieldCount : eastl::integral_constant<usize, sizeof...(Args) - 1> {};

  template <typename T, typename... Args>
  struct FieldCount<T, eastl::void_t<decltype(T{Args{}...})>, Args...>
    : FieldCount<T, void, Args..., AnyField> {};

  /// Concept satisfied by aggregate types with at most 32 fields.
  template <typename T>
  concept ReflectableAggregate =
    eastl::is_aggregate_v<eastl::remove_cvref_t<T>> &&
    (FieldCount<eastl::remove_cvref_t<T>>::value <= 32);

  template <typename Tuple>
  struct TupleRemoveRef;

  template <typename... Ts>
  struct TupleRemoveRef<eastl::tuple<Ts...>> {
    using type = eastl::tuple<eastl::remove_reference_t<Ts>...>;
  };

  /**
   * Reflects aggregate `T` into its SoA column types (`ValueTuple`) and row
   * reference view (`Ref`). Supports up to 32 fields via structured bindings;
   * 0- and 1-field types pass directly as `T` or `T&`.
   */
  template <
    ReflectableAggregate T,
    usize N = FieldCount<eastl::remove_cvref_t<T>>::value
  >
  struct AggregateTraits;

  template <typename T>
  struct AggregateTraits<T, 0> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T&) noexcept {
      return eastl::tuple<>{};
    }
    using ValueTuple = eastl::tuple<>;
    using Ref = T;
  };

  template <typename T>
  struct AggregateTraits<T, 1> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      return eastl::tie(v);
    }
    using ValueTuple = eastl::tuple<T>;
    using Ref = T&;
  };

  template <typename T>
  struct AggregateTraits<T, 2> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1] = v;
      return eastl::tie(f0, f1);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 3> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2] = v;
      return eastl::tie(f0, f1, f2);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 4> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3] = v;
      return eastl::tie(f0, f1, f2, f3);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 5> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4] = v;
      return eastl::tie(f0, f1, f2, f3, f4);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 6> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5] = v;
      return eastl::tie(f0, f1, f2, f3, f4, f5);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 7> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5, f6] = v;
      return eastl::tie(f0, f1, f2, f3, f4, f5, f6);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 8> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5, f6, f7] = v;
      return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 9> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8] = v;
      return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 10> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9] = v;
      return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 11> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10] = v;
      return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 12> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11] = v;
      return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 13> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12] = v;
      return eastl::tie(f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12);
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 14> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 15> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14] =
        v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 16> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 17> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 18> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 19> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 20> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 21> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 22> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 23> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 24> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 25> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 26> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 27> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 28> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 29> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 30> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 31> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29,
        f30
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29,
        f30
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

  template <typename T>
  struct AggregateTraits<T, 32> {
    EA_FORCE_INLINE static constexpr auto to_tuple(T& v) noexcept {
      auto& [
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29,
        f30, f31
      ] = v;
      return eastl::tie(
        f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15,
        f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29,
        f30, f31
      );
    }
    using Ref = decltype(to_tuple(eastl::declval<T&>()));
    using ValueTuple = typename TupleRemoveRef<Ref>::type;
  };

} // export namespace gen
