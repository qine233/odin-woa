#ifndef Q2Q_A660_HFI_H
#define Q2Q_A660_HFI_H

#include "q2q_a660_types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum q2q_hfi_result {
    Q2Q_HFI_OK = 0,
    Q2Q_HFI_EMPTY = 1,
    Q2Q_HFI_STALE = 2,
    Q2Q_HFI_INVALID = -1,
    Q2Q_HFI_TRUNCATED = -2,
    Q2Q_HFI_NO_SPACE = -3,
    Q2Q_HFI_PROTOCOL = -4,
    Q2Q_HFI_FIRMWARE_ERROR = -5
};

int q2q_hfi_header(uint32_t id, uint32_t dwords, uint32_t type, uint32_t sequence, uint32_t *header);
int q2q_hfi_peek(const uint32_t *ring, uint32_t size, uint32_t read, uint32_t write, int legacy,
    uint32_t *packet, uint32_t capacity, uint32_t *count, uint32_t *next_read);
int q2q_hfi_enqueue(uint32_t *ring, uint32_t size, uint32_t read, uint32_t write, int legacy,
    const uint32_t *packet, uint32_t count, uint32_t *next_write);
int q2q_hfi_ack(const uint32_t *packet, uint32_t count, int legacy, uint32_t request_header, uint32_t *firmware_error);

#ifdef __cplusplus
}
#endif

#endif
