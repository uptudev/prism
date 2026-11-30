/*
 * Global `operator new[]` / `operator delete` overrides routing EASTL and
 * standard allocations through `snmalloc`.
 */

#include <new>
#include <algorithm>
#include <cstddef>
#include <snmalloc/snmalloc.h>

using usize = std::size_t;

// Unaligned EASTL debug/named `operator new[]` hook
void* operator new[](
  usize size,
  const char*,
  int,
  unsigned,
  const char*,
  int
) { return snmalloc::alloc(size); }

// Aligned EASTL `operator new[]` hook; shifts the returned pointer when `alignment_offset` is non-zero
void* operator new[](
  usize size,
  usize alignment,
  usize alignment_offset,
  const char*,
  int,
  unsigned,
  const char*,
  int
) {
  alignment = std::max(alignment, sizeof(void*));
  if (alignment_offset == 0) return snmalloc::alloc_aligned(alignment, size);

  // snmalloc tracks the base slab from any interior pointer, so `dealloc` still works on the shifted address
  usize total_size = size + alignment_offset;
  void* raw = snmalloc::alloc_aligned(alignment, total_size);
  return static_cast<char*>(raw) + alignment_offset;
}

void operator delete(void* p) noexcept { snmalloc::dealloc(p); }
void operator delete[](void* p) noexcept { snmalloc::dealloc(p); }

void operator delete(void* p, usize size) noexcept {
  snmalloc::check_size(p, size);
  snmalloc::dealloc(p);
}

void operator delete[](void* p, usize size) noexcept {
  // Guard `check_size` in case `p` was shifted by `alignment_offset`
  if (p && snmalloc::external_pointer<snmalloc::Start>(p) == p) {
    snmalloc::check_size(p, size);
  }
  snmalloc::dealloc(p);
}

#if defined(_MSC_VER) || (__cplusplus >= 201703L)
void operator delete(void* p, std::align_val_t) noexcept { snmalloc::dealloc(p); }
void operator delete[](void* p, std::align_val_t) noexcept { snmalloc::dealloc(p); }
#endif
