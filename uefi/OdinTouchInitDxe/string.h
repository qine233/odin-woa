#ifndef _ODIN_SHIM_STRING_H
#define _ODIN_SHIM_STRING_H
#include <Library/BaseMemoryLib.h>
#include "stddef.h"
static inline void *memcpy(void *dst, const void *src, size_t n) {
  return CopyMem(dst, src, n);
}
static inline void *memset(void *dst, int c, size_t n) {
  return SetMem(dst, n, (UINT8)c);
}
static inline int memcmp(const void *a, const void *b, size_t n) {
  return (int)CompareMem(a, b, n);
}
#endif
