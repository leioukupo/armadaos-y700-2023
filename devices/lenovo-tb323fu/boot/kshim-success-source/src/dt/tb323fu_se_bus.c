/* SPDX-License-Identifier: MIT */
#include <Library/cr_geni_regs.h>
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <qcom_bus.h>
#include <tb323fu_se_bus.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

/* The cells that must read exactly as this boot found them once the round is
 * over: CrDK's own 26 saved registers, plus FORCE_DEFAULT_REG -- a mode bit
 * CrGeniInit sets and never saves. */
static const uint16_t MatchCells[] = {
    GENI_SE_FORCE_DEFAULT_REG, GENI_SE_OUTPUT_CTRL, GENI_SE_CGC_CTRL,
    GENI_SE_SER_M_CLK_CFG, GENI_SE_SER_S_CLK_CFG, GENI_SE_CLK_SEL,
    SPI_GENI_SE_CPHA, SPI_GENI_SE_LOOPBACK, SPI_GENI_SE_CPOL,
    SPI_GENI_SE_DEMUX_OUTPUT_INV, SPI_GENI_SE_DEMUX_SEL, GENI_SE_BYTE_GRAN,
    GENI_SE_DMA_MODE_EN, SPI_GENI_SE_TRANS_CFG, GENI_SE_TX_PACKING_CFG0,
    GENI_SE_TX_PACKING_CFG1, SPI_GENI_SE_WORD_LEN, GENI_SE_RX_PACKING_CFG0,
    GENI_SE_RX_PACKING_CFG1, GENI_SE_M_IRQ_EN, GENI_SE_S_IRQ_EN,
    GENI_SE_TX_WATERMARK_REG, GENI_SE_RX_WATERMARK_REG, GENI_SE_RX_RFR_WATERMARK_REG,
    GENI_SE_GSI_EVENT_EN, GENI_SE_IRQ_EN, GENI_SE_DMA_GENERAL_CFG,
};
/* A command word and a transfer length in a scratch register is what any SPI
 * driver leaves behind; these are published so a reader can see them, and are
 * not part of the handback verdict. */
static const uint16_t ScratchCells[] = {
    GENI_SE_M_CMD0, GENI_SE_M_CMD_CTRL_REG, GENI_SE_M_IRQ_STATUS,
    KSHIM_G5_SE_S_CMD_CTRL, SPI_GENI_SE_TX_TRANS_LEN, SPI_GENI_SE_RX_TRANS_LEN,
};
_Static_assert(sizeof(MatchCells) == KSHIM_SE_BUS_MATCH_COUNT * sizeof(uint16_t),
               "match list length");
_Static_assert(sizeof(ScratchCells) == KSHIM_SE_BUS_SCRATCH_COUNT * sizeof(uint16_t),
               "scratch list length");

/* The transfer bytes: no protocol meaning, four bytes so the packing and the
 * FIFO pump both have to work, asymmetric so an echo cannot be an accident. */
static const uint8_t BusTx[KSHIM_SE_BUS_PAYLOAD_BYTES] = { 0x5aU, 0xa5U, 0x12U, 0x34U };

struct BusSeam {
    kshim_se_clock_reader read;
    kshim_se_clock_writer write;
    kshim_se_bus_now now;
    kshim_se_bus_delay delay_us;
    void *context;
    uint64_t base;
};

/* CrDK hands its io callbacks absolute addresses (config.base + register), so
 * the seam must not add the base a second time -- it exists only to forward to
 * this launcher's reader/writer and to carry the poll delay. */
static uint32_t seam_read32(void *c, uintptr_t address)
{
    struct BusSeam *seam = c;
    return seam->read((uint64_t)address, seam->context);
}

static void seam_write32(void *c, uintptr_t address, uint32_t value)
{
    struct BusSeam *seam = c;
    seam->write((uint64_t)address, value, seam->context);
}

static uint64_t seam_now_us(void *c)
{
    struct BusSeam *seam = c;
    return seam->now ? seam->now(seam->context) : 0U;
}

static void seam_delay_us(void *c, uint32_t microseconds)
{
    struct BusSeam *seam = c;
    if (seam->delay_us) seam->delay_us(seam->context, microseconds);
}

static kshim_se_bus_trial_t SeBusTrial;

static uint32_t bus_cell(const kshim_se_clock_reader read, void *context,
                         uint64_t se_base, uint16_t offset)
{
    return read(se_base + offset, context);
}

static bool engine_usable(const kshim_se_bus_trial_t *t,
                          const struct kshim_nvt_board *board)
{
    if (board->se_base != KSHIM_G5_SE_BASE) return false;
    if (board->se_size < KSHIM_G5_SE_SIZE) return false;
    /* The watch list reaches 0x2008 (层6e), so a smaller window means this
     * table describes a different block than the one we would be writing. */
    if (board->se_base + KSHIM_G5_SE_FIFO_IF_DISABLE + 4U > board->se_base + board->se_size)
        return false;
    (void)t;
    return true;
}

int kshim_se_bus_trial(kshim_se_clock_reader read, kshim_se_clock_writer write,
                       kshim_se_clock_pause pause, kshim_se_bus_now now,
                       kshim_se_bus_delay delay_us, void *context,
                       const struct kshim_nvt_mmio *basis,
                       const struct kshim_nvt_board *board, kshim_se_bus_trial_t *out)
{
    if (!read || !write || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->refused = true;
    if (!board || !basis || !basis->collected) return 0;
    if (!engine_usable(out, board)) return 0;
    out->se_base = board->se_base;
    out->se_size = board->se_size;

    /* No clock, no business inside the engine: a load from an unpowered GENI
     * block on this family can hang the bus (层6c's rule, still in force). */
    if (kshim_se_clock_claim(read, write, pause, context, basis, &out->clock) != 0)
        return 0;
    /* Only a branch we powered up ourselves is ours to drive. If this boot found
     * the vote set or the branch running, somebody else owns the engine and
     * writing its cells would be a change we can neither attribute nor undo. */
    out->clock_claimed = out->clock.enabled_ack;
    if (!out->clock_claimed) {
        (void)kshim_se_clock_release(read, write, pause, context, &out->clock);
        return 0;
    }

    struct BusSeam seam = { read, write, now, delay_us, context, 0U };
    const uint64_t se = board->se_base;

    /* Baseline everything we intend to compare, before a single write. */
    out->if_disable_before = read(se + GENI_SE_IF_DISABLE_RO, context);
    out->lock_before = read(se + KSHIM_G5_SE_FIFO_IF_DISABLE, context);
    for (unsigned i = 0; i < KSHIM_SE_BUS_MATCH_COUNT; ++i) {
        out->match_offset[i] = MatchCells[i];
        out->match_before[i] = read(se + MatchCells[i], context);
    }
    for (unsigned i = 0; i < KSHIM_SE_BUS_SCRATCH_COUNT; ++i) {
        out->scratch_offset[i] = ScratchCells[i];
        out->scratch_before[i] = read(se + ScratchCells[i], context);
    }
    out->force_default_before = out->match_before[0];
    out->ser_clk_before = bus_cell(read, context, se, GENI_SE_SER_M_CLK_CFG);

    /* Open the FIFO interface (层6f's proven borrow) because CrGeniInit refuses
     * a closed one. Restored on every path below. */
    out->fifo_lock_was_closed = (out->lock_before & 1U) != 0U;
    if (out->fifo_lock_was_closed) {
        write(se + KSHIM_G5_SE_FIFO_IF_DISABLE, out->lock_before & ~1U, context);
        out->lock_cleared = read(se + KSHIM_G5_SE_FIFO_IF_DISABLE, context);
        out->fifo_lock_opened = (out->lock_cleared & 1U) == 0U;
        out->if_disable_open = read(se + GENI_SE_IF_DISABLE_RO, context);
        out->if_disable_opened = (out->if_disable_open & 1U) == 0U;
    } else {
        out->fifo_lock_opened = true;
        out->if_disable_open = out->if_disable_before;
        out->if_disable_opened = (out->if_disable_before & 1U) == 0U;
    }

    if (!now || !delay_us) {
        /* CrDK bounds every wait with now_us(); without a timer the transfer
         * would be an unbounded spin, so it does not happen. */
        out->no_timer = true;
    } else if (out->if_disable_opened) {
        struct CrGeni bus;
        struct CrGeniConfig config;
        struct CrIo io = { &seam, seam_read32, seam_write32, seam_now_us, seam_delay_us };
        memset(&bus, 0, sizeof(bus));
        config = (struct CrGeniConfig){
            .base = (uintptr_t)se,
            .size = (size_t)board->se_size,
            .protocol = CR_GENI_SPI,
            .source_hz = KSHIM_G5_SE_RATE_19P2MHZ,
            .speed_hz = KSHIM_SE_BUS_SPEED_HZ,
            .clock_index = 0,           /* TCXO straight through: no DFS (R1b)  */
            .spi_mode = 0,              /* mode 0, as 层6c found the engine set  */
            .chip_select = board->chip_select <= 3U ? board->chip_select : 0U,
        };
        out->init_result = CrGeniInit(&bus, &config, &io);
        out->init_ok = out->init_result == 0;
        if (out->init_ok) {
            /* Keep the bytes inside the engine: no pin is muxed, nothing on the
             * board sees this. CrDK saves this cell, so Quiesce puts it back. */
            out->loopback_found = bus_cell(read, context, se, SPI_GENI_SE_LOOPBACK);
            out->loopback_asked = (out->loopback_found & ~3U) | SPI_GENI_LOOPBACK_ENABLE;
            write(se + SPI_GENI_SE_LOOPBACK, out->loopback_asked, context);
            out->loopback_on = read(se + SPI_GENI_SE_LOOPBACK, context);
            out->loopback_readback_on = (out->loopback_on & SPI_GENI_LOOPBACK_ENABLE) != 0U;
            if (out->loopback_readback_on) {
                uint8_t rx[KSHIM_SE_BUS_PAYLOAD_BYTES] = { 0 };
                struct CrSpiSegment segment = {
                    .tx = BusTx, .rx = rx, .length = KSHIM_SE_BUS_PAYLOAD_BYTES,
                    .delay_us = 0,
                };
                out->xfer_result = CrGeniSpiTransfer(&bus, &segment, 1U, 0U);
                out->xfer_ok = out->xfer_result == 0;
                for (unsigned i = 0; i < KSHIM_SE_BUS_PAYLOAD_BYTES; ++i) {
                    out->tx_word |= (uint32_t)BusTx[i] << (i * 8U);
                    out->rx_word |= (uint32_t)rx[i] << (i * 8U);
                }
                out->echo_ok = out->xfer_ok && out->rx_word == out->tx_word;
                out->irq_at_done = read(se + GENI_SE_M_IRQ_STATUS, context);
            }
            (void)CrGeniQuiesce(&bus);
            out->loopback_after = read(se + SPI_GENI_SE_LOOPBACK, context);
            out->loopback_back_to_found = out->loopback_after == out->loopback_found;
            /* The cell CrDK writes but does not save: put back what this boot
             * read, then re-read the whole watch list. */
            write(se + GENI_SE_FORCE_DEFAULT_REG, out->force_default_before, context);
            out->force_default_after = read(se + GENI_SE_FORCE_DEFAULT_REG, context);
            out->force_default_restored = out->force_default_after == out->force_default_before;
        }
    }

    out->ser_clk_after = bus_cell(read, context, se, GENI_SE_SER_M_CLK_CFG);
    for (unsigned i = 0; i < KSHIM_SE_BUS_MATCH_COUNT; ++i) {
        uint32_t found = read(se + MatchCells[i], context);
        out->match_after[i] = found;
        if (found != out->match_before[i]) {
            if (!out->mismatch_count) {
                out->mismatch_offset = MatchCells[i];
                out->mismatch_expected = out->match_before[i];
                out->mismatch_found = found;
            }
            ++out->mismatch_count;
        }
    }
    for (unsigned i = 0; i < KSHIM_SE_BUS_SCRATCH_COUNT; ++i)
        out->scratch_after[i] = read(se + ScratchCells[i], context);
    out->all_match = out->mismatch_count == 0U;

    /* Give the lock back, then the clock. */
    write(se + KSHIM_G5_SE_FIFO_IF_DISABLE, out->lock_before, context);
    out->lock_after = read(se + KSHIM_G5_SE_FIFO_IF_DISABLE, context);
    out->fifo_lock_restored = out->lock_after == out->lock_before;
    out->if_disable_after = read(se + GENI_SE_IF_DISABLE_RO, context);
    (void)kshim_se_clock_release(read, write, pause, context, &out->clock);

    out->attempted = true;
    out->refused = false;
    return 0;
}

void kshim_se_bus_record(const kshim_se_bus_trial_t *trial)
{
    if (!trial) return;
    SeBusTrial = *trial;
}

int kshim_se_bus_snapshot(kshim_se_bus_trial_t *trial)
{
    if (!SeBusTrial.attempted) return -ENODATA;
    if (trial) *trial = SeBusTrial;
    return 0;
}

static const char *bus_yes(bool value) { return value ? "yes" : "no"; }

void kshim_se_bus_report(const kshim_se_bus_trial_t *t)
{
    if (!t) return;
    printf("se bus try=%d refuse=%d clk=%s lock %08x->%08x->%08x\n", (int)t->attempted,
           (int)t->refused, bus_yes(t->clock_claimed), t->lock_before,
           t->lock_cleared, t->lock_after);
    printf("se bus ifdis %08x->%08x->%08x open=%s\n", t->if_disable_before,
           t->if_disable_open, t->if_disable_after, bus_yes(t->if_disable_opened));
    printf("se bus init=%d xfer=%d lb %08x->%08x->%08x echo=%s\n", t->init_result,
           t->xfer_result, t->loopback_found, t->loopback_on,
           t->loopback_after, bus_yes(t->echo_ok));
    printf("se bus tx %08x rx %08x irq %08x\n", t->tx_word, t->rx_word, t->irq_at_done);
    printf("se bus handback checked=%u mismatch=%u off %04x want %08x got %08x\n",
           KSHIM_SE_BUS_MATCH_COUNT, t->mismatch_count, t->mismatch_offset,
           t->mismatch_expected, t->mismatch_found);
    printf("se bus force %08x->%08x serclk %08x->%08x all=%s\n", t->force_default_before,
           t->force_default_after, t->ser_clk_before, t->ser_clk_after,
           bus_yes(t->all_match));
}

/* version, flags, the window, the two result codes, the handback counters, the
 * FIFO-lock and interface-status triples, the loopback sequence, the two clock
 * cells we touched, the payload words, the clock claim summary, then the whole
 * watch list: offsets, this boot's values, and the values after teardown. */
#define KSHIM_SE_BUS_CELLS (38U + KSHIM_SE_BUS_MATCH_COUNT * 3U + \
                            KSHIM_SE_BUS_SCRATCH_COUNT * 3U)

int kshim_se_bus_export(void *fdt)
{
    if (!SeBusTrial.attempted) return -ENODATA;
    int chosen = fdt_path_offset(fdt, "/chosen");
    if (chosen < 0) return chosen;

    uint32_t flags = (SeBusTrial.attempted ? KSHIM_SE_BUS_FLAG_ATTEMPTED : 0U) |
                     (SeBusTrial.refused ? KSHIM_SE_BUS_FLAG_REFUSED : 0U) |
                     (SeBusTrial.clock_claimed ? KSHIM_SE_BUS_FLAG_CLOCK_CLAIMED : 0U) |
                     (SeBusTrial.fifo_lock_was_closed ? KSHIM_SE_BUS_FLAG_LOCK_WAS_CLOSED : 0U) |
                     (SeBusTrial.fifo_lock_opened ? KSHIM_SE_BUS_FLAG_LOCK_OPENED : 0U) |
                     (SeBusTrial.if_disable_opened ? KSHIM_SE_BUS_FLAG_IF_DISABLE_OPEN : 0U) |
                     (SeBusTrial.fifo_lock_restored ? KSHIM_SE_BUS_FLAG_LOCK_RESTORED : 0U) |
                     (SeBusTrial.no_timer ? KSHIM_SE_BUS_FLAG_NO_TIMER : 0U) |
                     (SeBusTrial.init_ok ? KSHIM_SE_BUS_FLAG_INIT_OK : 0U) |
                     (SeBusTrial.xfer_ok ? KSHIM_SE_BUS_FLAG_XFER_OK : 0U) |
                     (SeBusTrial.echo_ok ? KSHIM_SE_BUS_FLAG_ECHO_OK : 0U) |
                     (SeBusTrial.loopback_readback_on ? KSHIM_SE_BUS_FLAG_LOOPBACK_ON : 0U) |
                     (SeBusTrial.loopback_back_to_found ? KSHIM_SE_BUS_FLAG_LOOPBACK_BACK : 0U) |
                     (SeBusTrial.force_default_restored ? KSHIM_SE_BUS_FLAG_FORCE_RESTORED : 0U) |
                     (SeBusTrial.all_match ? KSHIM_SE_BUS_FLAG_ALL_MATCH : 0U) |
                     (SeBusTrial.clock.restored_ok ? KSHIM_SE_BUS_FLAG_CLOCK_RESTORED : 0U);
    fdt32_t record[KSHIM_SE_BUS_CELLS];
    unsigned at = 0;
    record[at++] = cpu_to_fdt32(KSHIM_SE_BUS_EXPORT_VERSION);
    record[at++] = cpu_to_fdt32(flags);
    record[at++] = cpu_to_fdt32((uint32_t)(SeBusTrial.se_base >> 32));
    record[at++] = cpu_to_fdt32((uint32_t)(SeBusTrial.se_base & 0xFFFFFFFFU));
    record[at++] = cpu_to_fdt32((uint32_t)(SeBusTrial.se_size >> 32));
    record[at++] = cpu_to_fdt32((uint32_t)(SeBusTrial.se_size & 0xFFFFFFFFU));
    record[at++] = cpu_to_fdt32((uint32_t)SeBusTrial.init_result);
    record[at++] = cpu_to_fdt32((uint32_t)SeBusTrial.xfer_result);
    record[at++] = cpu_to_fdt32(KSHIM_SE_BUS_MATCH_COUNT);
    record[at++] = cpu_to_fdt32(SeBusTrial.mismatch_count);
    record[at++] = cpu_to_fdt32(SeBusTrial.mismatch_offset);
    record[at++] = cpu_to_fdt32(SeBusTrial.mismatch_expected);
    record[at++] = cpu_to_fdt32(SeBusTrial.mismatch_found);
    record[at++] = cpu_to_fdt32(SeBusTrial.if_disable_before);
    record[at++] = cpu_to_fdt32(SeBusTrial.if_disable_open);
    record[at++] = cpu_to_fdt32(SeBusTrial.if_disable_after);
    record[at++] = cpu_to_fdt32(SeBusTrial.lock_before);
    record[at++] = cpu_to_fdt32(SeBusTrial.lock_cleared);
    record[at++] = cpu_to_fdt32(SeBusTrial.lock_after);
    record[at++] = cpu_to_fdt32(SeBusTrial.loopback_found);
    record[at++] = cpu_to_fdt32(SeBusTrial.loopback_asked);
    record[at++] = cpu_to_fdt32(SeBusTrial.loopback_on);
    record[at++] = cpu_to_fdt32(SeBusTrial.loopback_after);
    record[at++] = cpu_to_fdt32(SeBusTrial.force_default_before);
    record[at++] = cpu_to_fdt32(SeBusTrial.force_default_after);
    record[at++] = cpu_to_fdt32(SeBusTrial.ser_clk_before);
    record[at++] = cpu_to_fdt32(SeBusTrial.ser_clk_after);
    record[at++] = cpu_to_fdt32(SeBusTrial.tx_word);
    record[at++] = cpu_to_fdt32(SeBusTrial.rx_word);
    record[at++] = cpu_to_fdt32(SeBusTrial.irq_at_done);
    record[at++] = cpu_to_fdt32(SeBusTrial.clock.polls_at_ack);
    record[at++] = cpu_to_fdt32(SeBusTrial.clock.polls_at_release);
    record[at++] = cpu_to_fdt32(SeBusTrial.clock.vote_before);
    record[at++] = cpu_to_fdt32(SeBusTrial.clock.vote_asked);
    /* Not vote_after: that cell is the claim's read-back. What matters at
     * handoff is where the branch's own status ended up, and that the vote is
     * back to the value this boot found (clock_restored). */
    record[at++] = cpu_to_fdt32(SeBusTrial.clock.halt_at_enable);
    record[at++] = cpu_to_fdt32(SeBusTrial.clock.halt_after_restore);
    record[at++] = cpu_to_fdt32(SeBusTrial.clock.rcg_before);
    record[at++] = cpu_to_fdt32(SeBusTrial.clock.rcg_after);
    for (unsigned i = 0; i < KSHIM_SE_BUS_MATCH_COUNT; ++i)
        record[at++] = cpu_to_fdt32(SeBusTrial.match_offset[i]);
    for (unsigned i = 0; i < KSHIM_SE_BUS_MATCH_COUNT; ++i)
        record[at++] = cpu_to_fdt32(SeBusTrial.match_before[i]);
    for (unsigned i = 0; i < KSHIM_SE_BUS_MATCH_COUNT; ++i)
        record[at++] = cpu_to_fdt32(SeBusTrial.match_after[i]);
    for (unsigned i = 0; i < KSHIM_SE_BUS_SCRATCH_COUNT; ++i)
        record[at++] = cpu_to_fdt32(SeBusTrial.scratch_offset[i]);
    for (unsigned i = 0; i < KSHIM_SE_BUS_SCRATCH_COUNT; ++i)
        record[at++] = cpu_to_fdt32(SeBusTrial.scratch_before[i]);
    for (unsigned i = 0; i < KSHIM_SE_BUS_SCRATCH_COUNT; ++i)
        record[at++] = cpu_to_fdt32(SeBusTrial.scratch_after[i]);
    if (at != KSHIM_SE_BUS_CELLS) return -EINVAL;
    char name[24];
    snprintf(name, sizeof(name), "kshim,se-bus-v%u", KSHIM_SE_BUS_EXPORT_VERSION);
    return fdt_setprop(fdt, chosen, name, record, sizeof(record));
}
