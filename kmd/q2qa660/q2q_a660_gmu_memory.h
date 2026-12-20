/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q2Q_A660_GMU_MEMORY_H
#define Q2Q_A660_GMU_MEMORY_H
#include <ntifs.h>
#include "q2q_a660_hfi_memory.h"

typedef struct _Q2Q_GMU_MEMORY Q2Q_GMU_MEMORY;
typedef BOOLEAN (*Q2Q_GMU_MEMORY_GATE)(PVOID context);

/* PASSIVE_LEVEL, serialized, kernel-owned arguments only. One CB4/SID5/HLOS
 * native range contains six measured fixed firmware regions and separate
 * HFI/log children. No physical addresses, MDLs, flags or VAs from usermode.
 * The gate must sample live reset-held/power state before every operation.
 * Errors may return a retained owner: NEVER treat it as usable or free it.
 */
NTSTATUS Q2qGmuMemoryOpen(PDEVICE_OBJECT device, PFILE_OBJECT file,
    Q2Q_GMU_MEMORY_GATE gate, PVOID context, Q2Q_GMU_MEMORY **owner);
NTSTATUS Q2qGmuMemoryPrepare(Q2Q_GMU_MEMORY *owner);
NTSTATUS Q2qGmuMemoryPublish(Q2Q_GMU_MEMORY *owner);
NTSTATUS Q2qGmuMemoryView(Q2Q_GMU_MEMORY *owner, ULONG slot,
    PVOID *cpu, ULONGLONG *iova, SIZE_T *bytes);
NTSTATUS Q2qGmuMemoryPlan(Q2Q_GMU_MEMORY *owner, struct q2q_hfi_memory_plan *plan);
NTSTATUS Q2qGmuMemoryClose(Q2Q_GMU_MEMORY **owner);

/* Sticky and called BEFORE the first possible reset-release write.
 * No API clears it. Close refuses ALL unmap/free/dereference operations
 * afterwards, even on timeout, callback failure or a later reset assertion.
 * This is backing retention, not proof that driver code can be unloaded.
 * The containing driver must separately establish callback/code lifetime.
 */
NTSTATUS Q2qGmuMemoryMarkRelease(Q2Q_GMU_MEMORY *owner);
BOOLEAN Q2qGmuMemoryRetained(const Q2Q_GMU_MEMORY *owner);
/* After retention becomes terminal, drop the caller's gate pointer/context.
 * Retained objects must not keep a callback into a diagnostic image that the
 * PnP framework may unload. This never releases native parents or backing. */
NTSTATUS Q2qGmuMemorySealRetention(Q2Q_GMU_MEMORY *owner);
#endif
