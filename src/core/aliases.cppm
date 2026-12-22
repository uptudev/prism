/*
 * aliases
 *
 * This module makes my life a little easier by implementing common stdlib
 * types as global aliases, in the same vein as Rust does.
 */
module;
#include <atomic>
#include <cstddef>
#include <optional>

export module aliases;
// shortened aliases to platform-specific index types
export using usize = std::size_t;
export using a_usize = std::atomic_size_t;

// Rust-like Option wrapper style
export template <typename T>
using Option = std::optional<T>;
struct NoneType {
  template <typename T> constexpr operator std::optional<T>() const noexcept {
    return std::nullopt;
  }
};
export inline constexpr NoneType None;

// memory order shorthands
export std::memory_order mem_acq = std::memory_order_acquire;
export std::memory_order mem_rel = std::memory_order_release;
export std::memory_order mem_rlx = std::memory_order_relaxed;
export std::memory_order mem_cst = std::memory_order_seq_cst;
