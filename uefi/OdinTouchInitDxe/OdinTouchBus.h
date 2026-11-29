/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * odin (SM8350) touch bus glue: wires the reusable Qualcomm GENI SPI controller component
 * (QcomGeniSpi, geni_spi_read_info/init/setup/set_clock/transfer) to this board's serial
 * engine, pins and clocks.
 *
 * This layer runs in the firmware. The kernel cannot be given the SE11 register window
 * through /arm-io, because the ADT arm-io base aligns down to 16 MiB and must stay non-zero
 * while SE11 sits at 0xa8c000; see the odin device-tree citations in OdinTouchBoard.h.
 *
 * The caller (platform code in uefi-odin) supplies:
 *   - a word pointer to the mapped SE11 window and to the QUP wrapper
 *   - a microsecond delay
 *   - the serial-engine source clock rate once the GCC branch is enabled
 * Clock and pin programming is deliberately not guessed here: odin_ts_prepare() refuses to
 * run until OdinTouchBoard.h reports its required inputs complete.
 */
#ifndef ODIN_TOUCH_BUS_H
#define ODIN_TOUCH_BUS_H

#include <stddef.h>
#include <stdint.h>

#include "GeniSpi.h"
#include "OdinTouchBoard.h"

struct odin_ts_io {
    void *se_ctx;        /* passed straight through to the SE callbacks */
    void *wrapper_ctx;   /* read-only: the wrapper hardware version register */
    void *delay_ctx;
    void (*delay_us)(void *ctx, unsigned us);
};

/* Board description of the engine, filled from the constants in OdinTouchBoard.h. */
struct odin_ts_bus {
    struct geni_spi spi;
    uint32_t se_hz;      /* programmed SE source clock, from the RCG actually selected */
    int prepared;
    int fifo_mode;       /* 0 unknown, 1 FIFO usable, 0 with reason recorded */
    uint32_t deny_reason;
};

/* Word index of a byte register offset, for a controller mapped as plain MMIO. */
static inline unsigned odin_ts_word(uint32_t reg) { return reg / 4u; }

/* Populate the geni_spi structure for odin's SE11. Returns 0 or one of the GENI_ERR_ codes.
 * It performs no register access; call odin_ts_read_info() for that. */
int odin_ts_prepare(struct odin_ts_bus *bus, const struct odin_ts_io *io);

/* Read the engine identity and FIFO geometry. Refuses while the board facts are incomplete. */
int odin_ts_read_info(struct odin_ts_bus *bus);

/* Select SPI mode 0 with the board's chip select and program the device rate (7 MHz on odin)
 * from the supplied source clock. sclk_hz must be the rate the RCG was actually set to. */
int odin_ts_configure(struct odin_ts_bus *bus, unsigned sclk_hz);

/* One full-duplex transfer, chip select held throughout, as required by the FocalTech protocol. */
int odin_ts_transfer(struct odin_ts_bus *bus, const uint8_t *tx, uint8_t *rx, size_t len);

#endif /* ODIN_TOUCH_BUS_H */
