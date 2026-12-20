/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q2Q_A660_GMU_POWER_H
#define Q2Q_A660_GMU_POWER_H
#include "q2q_a660_gmu_memory.h"

NTSTATUS Q2qGmuMemoryPowerCheck(Q2Q_GMU_MEMORY *owner, ULONG *active_count);
NTSTATUS Q2qGmuMemoryActivate(Q2Q_GMU_MEMORY *owner);
NTSTATUS Q2qGmuMemoryAssociationCheck(Q2Q_GMU_MEMORY *owner);
NTSTATUS Q2qValidateAssociationCallback(PVOID interface, ULONG offset, ULONG rva, PVOID *function);
#endif
