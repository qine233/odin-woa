/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* odin touch bus glue. See OdinTouchBus.h for the contract and why this runs in firmware. */
#include "OdinTouchBus.h"

#include <stddef.h>

/* Default MMIO accessors for a caller that maps the SE window as ordinary readable memory.
 * The FocalTech engine needs no special ordering beyond a barrier, which the platform's
 * own readl/writel is expected to provide; these helpers only turn byte offsets into words. */
static uint32_t odin_mmio_rd(void *ctx, uint32_t reg) {
    volatile uint32_t *base = (volatile uint32_t *)ctx;
    return base[odin_ts_word(reg)];
}

static void odin_mmio_wr(void *ctx, uint32_t reg, uint32_t value) {
    volatile uint32_t *base = (volatile uint32_t *)ctx;
    base[odin_ts_word(reg)] = value;
}

static uint32_t odin_wrapper_rd(void *ctx, uint32_t reg) {
    volatile uint32_t *base = (volatile uint32_t *)ctx;
    return base[odin_ts_word(reg)];
}

int odin_ts_prepare(struct odin_ts_bus *bus, const struct odin_ts_io *io) {
    if (bus == NULL || io == NULL) {
        return GENI_ERR_PARAM;
    }
    if (io->se_ctx == NULL || io->wrapper_ctx == NULL || io->delay_us == NULL) {
        return GENI_ERR_PARAM;
    }

    bus->spi.se.ctx = io->se_ctx;
    bus->spi.se.rd = odin_mmio_rd;
    bus->spi.se.wr = odin_mmio_wr;
    bus->spi.se.delay_us = io->delay_us;

    /* The wrapper is only consulted for its hardware version register. */
    bus->spi.wrapper.ctx = io->wrapper_ctx;
    bus->spi.wrapper.rd = odin_wrapper_rd;
    bus->spi.wrapper.wr = NULL;
    bus->spi.wrapper.delay_us = io->delay_us;

    /* The engine is not configured to use the SE DMA path by default: the touch protocol
     * exchanges short commands, and the FIFO mode needs no SMMU stream ownership here. The
     * caller may raise use_dma after read_info reports the FIFO interface is disabled, in
     * which case the GPI channels quoted in OdinTouchBoard.h (gpi_dma1, SE index 3) are the
     * ones to program. */
    bus->spi.use_dma = 0;
    bus->spi.poll_only = 1;
    bus->spi.poll_limit = 200000u;
    bus->se_hz = 0;
    bus->prepared = 1;
    bus->fifo_mode = 0;
    bus->deny_reason = 0;
    return 0;
}

int odin_ts_read_info(struct odin_ts_bus *bus) {
    int ret;

    if (bus == NULL || !bus->prepared) {
        return GENI_ERR_PARAM;
    }
    /* Refuse before touching registers while the board still lacks its clock and pin facts.
     * This is the guard that keeps an odin build from silently reusing SM8550 numbers. */
    if (!tb_inputs_complete()) {
        bus->deny_reason = 1u;
        return GENI_ERR_NOTSUP;
    }

    ret = geni_spi_read_info(&bus->spi);
    if (ret != 0) {
        return ret;
    }
    bus->fifo_mode = bus->spi.info.fifo_disabled ? 0 : 1;
    return 0;
}

int odin_ts_configure(struct odin_ts_bus *bus, unsigned sclk_hz) {
    int ret;

    if (bus == NULL || !bus->prepared || sclk_hz == 0) {
        return GENI_ERR_PARAM;
    }
    if (!bus->fifo_mode) {
        return GENI_ERR_NOTSUP;
    }

    /* Board wiring: mode 0, chip select 0 on the SE's own line, 7 MHz device rate. */
    ret = geni_spi_init(&bus->spi);
    if (ret != 0) {
        return ret;
    }
    ret = geni_spi_setup(&bus->spi, 0, 0);
    if (ret != 0) {
        return ret;
    }
    ret = geni_spi_set_clock(&bus->spi, TB_DEV_SPI_HZ, sclk_hz, 0);
    if (ret != 0) {
        return ret;
    }
    bus->se_hz = sclk_hz;
    return 0;
}

int odin_ts_transfer(struct odin_ts_bus *bus, const uint8_t *tx, uint8_t *rx, size_t len) {
    if (bus == NULL || !bus->prepared || len == 0) {
        return GENI_ERR_PARAM;
    }
    /* The FocalTech protocol reads the whole frame in transactions of tens to hundreds of
     * bytes; a 4 KiB cap keeps a caller's mistake from hanging the poll loop. */
    if (len > 4096u) {
        return GENI_ERR_NOTSUP;
    }
    /* keep_cs is left to the caller's transaction shape: the protocol issues one full-duplex
     * command per call, so the engine may drop the line afterwards. */
    return geni_spi_transfer(&bus->spi, tx, rx, len, 0);
}
