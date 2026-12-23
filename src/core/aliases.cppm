module;
#include <atomic>
#include <cstddef>

#include <EASTL/optional.h>

/**
 * aliases
 *
 * This module makes my life a little easier by implementing common stdlib
 * types as global aliases, in the same vein as Rust does.
 */
export module aliases;

/// Unsigned pointer-sized integer for indexing and sizes
export using usize = std::size_t;
/// Atomic unsigned pointer-sized integer
export using a_usize = std::atomic_size_t;

/// Rust-like Option wrapper backed by ``EASTL::optional``
export template <typename T>
using Option = eastl::optional<T>;

struct NoneType {
  template <typename T>
  [[nodiscard]] constexpr operator eastl::optional<T>() const noexcept {
    return eastl::nullopt;
  }
};

/// Sentinel value convertible to an empty `Option<T>`
export inline constexpr NoneType NONE{};

/* Memory order shorthands */

/// Shorthand for `std::memory_order_acquire`
export inline constexpr std::memory_order MEM_ACQ = std::memory_order_acquire;
/// Shorthand for `std::memory_order_release`
export inline constexpr std::memory_order MEM_REL = std::memory_order_release;
/// Shorthand for `std::memory_order_relaxed`
export inline constexpr std::memory_order MEM_RLX = std::memory_order_relaxed;
/// Shorthand for `std::memory_order_seq_cst`
export inline constexpr std::memory_order MEM_CST = std::memory_order_seq_cst;
