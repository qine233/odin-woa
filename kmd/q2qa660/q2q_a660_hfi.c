#include "q2q_a660_hfi.h"

static uint32_t packet_size(uint32_t header)
{
    return (header >> 8) & 255U;
}

static int ring_valid(uint32_t size, uint32_t read, uint32_t write, int legacy)
{
    return size >= 8U && size <= 65536U && (size & (size - 1U)) == 0U &&
        read < size && write < size && (legacy == 0 || legacy == 1) &&
        (legacy || ((read | write) & 3U) == 0U);
}

int q2q_hfi_header(uint32_t id, uint32_t dwords, uint32_t type, uint32_t sequence, uint32_t *header)
{
    if (!header || id > 255U || dwords == 0U || dwords > 255U || type > 15U || sequence > 4095U)
        return Q2Q_HFI_INVALID;
    *header = id | (dwords << 8) | (type << 16) | (sequence << 20);
    return Q2Q_HFI_OK;
}

int q2q_hfi_peek(const uint32_t *ring, uint32_t size, uint32_t read, uint32_t write, int legacy,
    uint32_t *packet, uint32_t capacity, uint32_t *count, uint32_t *next_read)
{
    uint32_t words, occupied, consumed, index;
    if (!ring || !packet || !count || !next_read || count == next_read || !ring_valid(size, read, write, legacy) ||
        capacity == 0U || capacity > 255U)
        return Q2Q_HFI_INVALID;
    *count = 0;
    *next_read = read;
    occupied = (write - read) & (size - 1U);
    if (!occupied)
        return Q2Q_HFI_EMPTY;
    words = packet_size(ring[read]);
    if (!words)
        return Q2Q_HFI_PROTOCOL;
    consumed = legacy ? words : (words + 3U) & ~3U;
    if (words > capacity || consumed > occupied)
        return Q2Q_HFI_TRUNCATED;
    for (index = 0; index < words; ++index)
        packet[index] = ring[(read + index) & (size - 1U)];
    *count = words;
    *next_read = (read + consumed) & (size - 1U);
    return Q2Q_HFI_OK;
}

int q2q_hfi_enqueue(uint32_t *ring, uint32_t size, uint32_t read, uint32_t write, int legacy,
    const uint32_t *packet, uint32_t count, uint32_t *next_write)
{
    uint32_t reserved, free_words, index;
    if (!ring || !packet || !next_write || !ring_valid(size, read, write, legacy) || count == 0U || count > 255U)
        return Q2Q_HFI_INVALID;
    *next_write = write;
    if (packet_size(packet[0]) != count)
        return Q2Q_HFI_PROTOCOL;
    reserved = legacy ? count : (count + 3U) & ~3U;
    free_words = (read - write - 1U) & (size - 1U);
    if (reserved > free_words)
        return Q2Q_HFI_NO_SPACE;
    for (index = 0; index < reserved; ++index)
        ring[(write + index) & (size - 1U)] = index < count ? packet[index] : 0xfafafafaU;
    *next_write = (write + reserved) & (size - 1U);
    return Q2Q_HFI_OK;
}

int q2q_hfi_ack(const uint32_t *packet, uint32_t count, int legacy, uint32_t request_header, uint32_t *firmware_error)
{
    uint32_t id, type;
    if (!packet || !firmware_error || count == 0U || count > 19U || (legacy != 0 && legacy != 1))
        return Q2Q_HFI_INVALID;
    *firmware_error = 0;
    if (packet_size(packet[0]) != count || packet_size(request_header) == 0U || ((request_header >> 16) & 15U) != 0U)
        return Q2Q_HFI_PROTOCOL;
    id = packet[0] & 255U;
    type = (packet[0] >> 16) & 15U;
    if (id == 100U) {
        if (count != 4U)
            return Q2Q_HFI_PROTOCOL;
        *firmware_error = packet[1];
        return Q2Q_HFI_FIRMWARE_ERROR;
    }
    if (id != 126U || type != (legacy ? 2U : 1U) || count < 3U)
        return Q2Q_HFI_PROTOCOL;
    if (packet[1] != request_header)
        return Q2Q_HFI_STALE;
    *firmware_error = packet[2];
    return packet[2] ? Q2Q_HFI_FIRMWARE_ERROR : Q2Q_HFI_OK;
}
