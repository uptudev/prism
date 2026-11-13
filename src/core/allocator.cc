module;
#include <new>
#include <algorithm>
#include <cstddef>
#include <snmalloc/snmalloc.h>

export module allocator;
/* 
 * This file contains overrides for default allocation behaviour to ensure EASTL
 * uses snmalloc over the default allocator.
 */

export void* operator new[](
  size_t size, 
  const char*, 
  int, 
  unsigned,
  const char*, 
  int
) { return snmalloc::alloc(size); }

export void* operator new[](
  size_t size, 
  size_t alignment, 
  size_t alignment_offset, 
  const char*, 
  int, 
  unsigned,
  const char*, 
  int
) {
  alignment = std::max(alignment, sizeof(void*));
  if (alignment_offset == 0) return snmalloc::alloc_aligned(alignment, size);

  size_t total_size = size + alignment_offset;
  void* raw = snmalloc::alloc_aligned(alignment, total_size);
  return static_cast<char*>(raw) + alignment_offset;
}

export void operator delete(void* p) noexcept { snmalloc::dealloc(p); }
export void operator delete[](void* p) noexcept { snmalloc::dealloc(p); }

export void operator delete(void* p, size_t size) noexcept {
  snmalloc::check_size(p, size);
  snmalloc::dealloc(p);
}

export void operator delete[](void* p, size_t size) noexcept {
  snmalloc::check_size(p, size);
  snmalloc::dealloc(p);
}

#if defined(_MSC_VER) || (__cplusplus >= 201703L)
export void operator delete(void* p, std::align_val_t) noexcept { snmalloc::dealloc(p); }
export void operator delete[](void* p, std::align_val_t) noexcept { snmalloc::dealloc(p); }
#endif
