/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef Q2Q_A660_HFI_V2_H
#define Q2Q_A660_HFI_V2_H
#include "q2q_a660_hfi.h"

/* Samsung KGSL HFI2 response dialect: ACK uses the original command ID,
 * type1, echoed request header and status. Error100 is an 18-dword record.
 * This is separate from the older id126 decoder; no live queues/hardware. */
int q2q_hfi_v2_response(const uint32_t *packet, uint32_t count,
    uint32_t request_header, uint32_t *firmware_error);
#endif
