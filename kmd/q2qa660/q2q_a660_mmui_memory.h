/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q2Q_A660_MMUI_MEMORY_H
#define Q2Q_A660_MMUI_MEMORY_H
#include <ntifs.h>

typedef struct _Q2Q_MMUI_MEMORY Q2Q_MMUI_MEMORY;
typedef struct _Q2Q_MMUI_BO Q2Q_MMUI_BO;

/* Kernel backend only. Every call requires PASSIVE_LEVEL and external
 * serialization for this owner. This API cannot accept UMD-supplied MDLs,
 * physical addresses, flags, bank descriptors or arbitrary IOVAs.
 *
 * Open takes its own file reference, queries and checks the original MMUIv2
 * provider, then creates the measured HLOS/VM4 4GiB+2MiB range. BO pages come
 * only from MmAllocatePagesForMdlEx and use the cache flags verified in trial
 * 123718. This does not establish GPU stream routing or submit GPU work.
 *
 * On any failed native mapping/unmapping/cleanup or untrusted query result,
 * objects remain owned and the owner becomes poisoned. A non-NULL output on
 * error means retention until reboot, NEVER a usable BO. The containing KMD
 * and its code must stay resident while any owner remains. Close refuses a
 * live BO or poisoned owner. A live BO must remain allocated until all GPU
 * users have completed; GPU fence ownership is the caller's responsibility.
 */
NTSTATUS Q2qMmuiMemoryOpen(PDEVICE_OBJECT device, PFILE_OBJECT file, Q2Q_MMUI_MEMORY **owner);
NTSTATUS Q2qMmuiMemoryClose(Q2Q_MMUI_MEMORY **owner);
NTSTATUS Q2qMmuiBoCreate(Q2Q_MMUI_MEMORY *owner, SIZE_T bytes, Q2Q_MMUI_BO **bo);
NTSTATUS Q2qMmuiBoDestroy(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO **bo);
NTSTATUS Q2qMmuiBoView(Q2Q_MMUI_MEMORY *owner, Q2Q_MMUI_BO *bo,
                     PVOID *cpu, ULONGLONG *iova, SIZE_T *bytes);
BOOLEAN Q2qMmuiMemoryMustRetain(const Q2Q_MMUI_MEMORY *owner);
#endif
