#ifndef _ODIN_SHIM_STDDEF_H
#define _ODIN_SHIM_STDDEF_H
#include <Uefi.h>
typedef UINTN size_t;
#ifndef NULL
#define NULL ((VOID *)0)
#endif
#endif
