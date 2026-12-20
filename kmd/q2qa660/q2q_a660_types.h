#ifndef Q2Q_A660_TYPES_H
#define Q2Q_A660_TYPES_H

#ifdef _KERNEL_MODE
#include <ntdef.h>
typedef UINT8 uint8_t;
typedef UINT32 uint32_t;
typedef UINT64 uint64_t;
#define UINT32_MAX ((uint32_t)0xffffffffU)
#define UINT64_C(value) value##ULL
C_ASSERT(sizeof(uint8_t) == 1);
C_ASSERT(sizeof(uint32_t) == 4);
C_ASSERT(sizeof(uint64_t) == 8);
#else
#include <stddef.h>
#include <stdint.h>
#endif

#endif
