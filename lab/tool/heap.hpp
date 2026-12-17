#pragma once
#include <cstdlib>
#include <malloc.h>
#include <new>
// Diagnostic builds only, single allocating thread during each measured
// interval.
#ifdef COUNT_HEAP
inline thread_local bool tracking = false;
inline thread_local size_t allocated = 0, peak = 0;
void *operator new(size_t n) {
  auto p = std::malloc(n ? n : 1);
  if (!p)
    throw std::bad_alloc();
  if (tracking) {
    allocated += malloc_usable_size(p);
    if (allocated > peak)
      peak = allocated;
  }
  return p;
}
void operator delete(void *p) noexcept {
  if (tracking && p)
    allocated -= malloc_usable_size(p);
  std::free(p);
}
void operator delete(void *p, size_t) noexcept { ::operator delete(p); }
#endif
