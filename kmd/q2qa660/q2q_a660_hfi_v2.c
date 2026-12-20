/* SPDX-License-Identifier: GPL-2.0-only */
#include "q2q_a660_hfi_v2.h"

int q2q_hfi_v2_response(const uint32_t *packet, uint32_t count,
    uint32_t request_header, uint32_t *firmware_error)
{
    uint32_t id, type;
    if (!packet || !firmware_error || !count || count > 19)
        return Q2Q_HFI_INVALID;
    *firmware_error = 0;
    if (((packet[0] >> 8) & 255U) != count || ((request_header >> 8) & 255U) == 0 ||
        ((request_header >> 16) & 15U) != 0)
        return Q2Q_HFI_PROTOCOL;
    id = packet[0] & 255U;
    type = (packet[0] >> 16) & 15U;
    if (id == 100U && type == 0) {
        if (count != 18) return Q2Q_HFI_PROTOCOL;
        *firmware_error = packet[1];
        return Q2Q_HFI_FIRMWARE_ERROR;
    }
    if (type != 1 || count < 3) return Q2Q_HFI_PROTOCOL;
    if (packet[1] != request_header) return Q2Q_HFI_STALE;
    if (id != (request_header & 255U)) return Q2Q_HFI_PROTOCOL;
    *firmware_error = packet[2];
    return packet[2] ? Q2Q_HFI_FIRMWARE_ERROR : Q2Q_HFI_OK;
}
