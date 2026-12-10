/* SPDX-License-Identifier: MIT */
/*
 * This round hands the serial engine to CrDK's FIFO driver, so the fake has to
 * be an engine, not a script. The register model follows the shape
 * qcom_bus_test.c already uses for CrDK's own tests (command latched by an
 * M_CMD0 write, CS asserted first, watermark bits pumped, bytes in and out of
 * the FIFO windows) and adds the two things this round is about:
 *
 *   - the read-only +0x64 mirror follows the writable 0x2008 lock, which is
 *     exactly what 层6f measured on hardware. CrGeniInit refuses a closed FIFO
 *     interface, so this single rule is what makes the round's ordering testable
 *     instead of assumed;
 *   - SPI loopback echoes only the bytes that have already gone out, so an
 *     "echo" cannot be the fake handing us an answer for free.
 *
 * The clock side is modeled with the values the board actually reports: vote
 * 0x152018 = 0, branch halt 0x1a9004 = 0x88004000 (bit31 = halted), rcg
 * 0x1a9014 = 0x80000000.
 */
#include <Library/cr_geni_regs.h>
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <qcom_bus.h>
#include <tb323fu_se_bus.h>
#include <tb323fu_se_clock.h>
#include <touch_nvt.h>

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SE       KSHIM_G5_SE_BASE
#define VOTE     (KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_VOTE_REG)
#define HALT     (KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_HALT)
#define RCG      (KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_RCG)
#define HALTED   0x88004000U      /* bit31 set: the shape 层1c read on hardware */
#define RUNNING  0x08004000U      /* bit31 clear: what 层6b-fix saw once voted  */

struct Engine {
    uint32_t regs[0x4000 / 4U];
    /* 层6f's causal rule, and the counterfactual the round has to survive. */
    bool mirror_follows_lock;
    bool echo_works;
    uint32_t vote, halt, rcg;
    unsigned commands, se_writes, gcc_writes;
    uint32_t opcode;
    size_t tx_length, rx_length, tx_sent, rx_received;
    uint8_t out[256];
    size_t out_count;
    bool active, cs;
    bool lock_written, cmd_seen;
};

static bool loopback_on(const struct Engine *e)
{
    return (e->regs[SPI_GENI_SE_LOOPBACK / 4U] & SPI_GENI_LOOPBACK_ENABLE) != 0U;
}

/* Bytes the engine can hand back right now: in loopback, nothing that has not
 * gone out yet comes back. */
static bool echoing(const struct Engine *e)
{
    return loopback_on(e) && e->echo_works && e->tx_length != 0U;
}

static size_t available_rx(const struct Engine *e)
{
    if (echoing(e)) return e->tx_sent < e->rx_length ? e->tx_sent : e->rx_length;
    /* Nothing wired to echo: the engine hands back zeros, which is exactly the
     * case where loopback was requested but never took effect. */
    return e->rx_length;
}

static uint32_t engine_read(struct Engine *e, uint32_t reg)
{
    if (reg == GENI_SE_IF_DISABLE_RO)
        return e->mirror_follows_lock
               ? (e->regs[KSHIM_G5_SE_FIFO_IF_DISABLE / 4U] & 1U) : 1U;
    if (reg == GENI_SE_FW_REVISION_RO)
        return e->regs[reg / 4U];
    if (reg == GENI_SE_STATUS)
        return e->active ? 1U : 0U;
    if (reg == GENI_SE_TX_FIFO_STATUS)
        return 0U;
    if (reg == GENI_SE_RX_FIFO_STATUS) {
        size_t remaining = available_rx(e) - e->rx_received;
        if (!remaining) return 0U;
        size_t chunk = remaining > 16U ? 16U : remaining;
        uint32_t value = (uint32_t)((chunk + 3U) / 4U);
        if (chunk == remaining) {
            value |= UINT32_C(1) << 31;
            value |= (uint32_t)(chunk % 4U) << 28;
        }
        return value;
    }
    if (reg == GENI_SE_RX_FIFOn) {
        uint32_t word = 0U;
        for (unsigned b = 0; b < 4U && e->rx_received < available_rx(e); ++b) {
            /* Echo of what already went out, byte for byte. */
            uint8_t byte = echoing(e) && e->rx_received < e->tx_sent
                           ? e->out[e->rx_received] : 0U;
            word |= (uint32_t)byte << (b * 8U);
            ++e->rx_received;
        }
        return word;
    }
    if (reg == GENI_SE_M_IRQ_STATUS) {
        if (!e->active) return 0U;
        uint32_t irq = 0U;
        if (e->tx_sent < e->tx_length) irq |= GENI_SE_M_IRQ_TX_FIFO_WATERMARK;
        size_t avail = available_rx(e);
        if (e->rx_received < avail) {
            irq |= GENI_SE_M_IRQ_RX_FIFO_WATERMARK;
            if (avail - e->rx_received <= 16U) irq |= GENI_SE_M_IRQ_RX_FIFO_LAST;
        }
        if (e->tx_sent == e->tx_length && e->rx_received == e->rx_length) {
            irq |= GENI_SE_M_IRQ_CMD_DONE;
            e->active = false;
            if (e->opcode == SPI_GENI_M_CMD_OPCODE_CS_ASSERT) e->cs = true;
            if (e->opcode == SPI_GENI_M_CMD_OPCODE_CS_DEASSERT) e->cs = false;
        }
        return irq;
    }
    return e->regs[reg / 4U];
}

static uint32_t read_cell(uint64_t address, void *context)
{
    struct Engine *e = context;
    if (address >= SE && address < SE + KSHIM_G5_SE_SIZE && !(address & 3U))
        return engine_read(e, (uint32_t)(address - SE));
    if (address == VOTE) return e->vote;
    if (address == HALT) return e->halt;
    if (address == RCG) return e->rcg;
    assert(!"read outside the two windows this round knows about");
    return 0U;
}

static void write_cell(uint64_t address, uint32_t value, void *context)
{
    struct Engine *e = context;
    if (address == VOTE) {
        ++e->gcc_writes;
        e->vote = value;
        e->halt = (value & (1U << KSHIM_G5_GCC_WRAP4_S0_BIT)) ? RUNNING : HALTED;
        e->rcg = (value & (1U << KSHIM_G5_GCC_WRAP4_S0_BIT)) ? 0x00000000U : 0x80000000U;
        return;
    }
    if (address == HALT || address == RCG) {
        assert(!"this round must never write the status cells");
        return;
    }
    if (address < SE || address >= SE + KSHIM_G5_SE_SIZE || (address & 3U)) {
        assert(!"write outside the windows this round knows about");
        return;
    }
    uint32_t reg = (uint32_t)(address - SE);
    ++e->se_writes;
    if (reg == KSHIM_G5_SE_FIFO_IF_DISABLE) e->lock_written = true;
    if (reg == GENI_SE_M_IRQ_CLEAR) return;
    if (reg == GENI_SE_TX_FIFOn) {
        assert(e->active);
        for (unsigned b = 0; b < 4U && e->tx_sent < e->tx_length; ++b) {
            assert(e->out_count < sizeof(e->out));
            e->out[e->out_count++] = (uint8_t)(value >> (b * 8U));
            ++e->tx_sent;
        }
        return;
    }
    e->regs[reg / 4U] = value;
    if (reg == GENI_SE_M_CMD0) {
        assert(!e->active);
        ++e->commands;
        e->cmd_seen = true;
        e->opcode = value >> 27;
        e->tx_length = (e->opcode & 1U) && e->opcode < 4U ?
                       e->regs[SPI_GENI_SE_TX_TRANS_LEN / 4U] : 0U;
        e->rx_length = (e->opcode & 2U) && e->opcode < 4U ?
                       e->regs[SPI_GENI_SE_RX_TRANS_LEN / 4U] : 0U;
        if (e->opcode < 4U) assert(e->cs);
        e->tx_sent = e->rx_received = 0U;
        e->active = true;
    }
}

static uint64_t FakeNow;
static uint64_t fake_now(void *context) { (void)context; return FakeNow; }
static void fake_delay(void *context, uint32_t us)
{
    (void)context;
    FakeNow += us;
}
static void fake_pause(void *context) { fake_delay(context, 50U); }

static struct Engine Engine;

static void engine_reset(void)
{
    memset(&Engine, 0, sizeof(Engine));
    FakeNow = 0U;
    Engine.mirror_follows_lock = true;
    Engine.echo_works = true;
    Engine.halt = HALTED;
    Engine.rcg = 0x80000000U;
    /* What the board actually reports: the FIFO interface closed, microcode
     * already speaking SPI, deep FIFOs, and a force-default cell that is not
     * zero so a careless "restore it to 0" would be caught. */
    Engine.regs[KSHIM_G5_SE_FIFO_IF_DISABLE / 4U] = 1U;
    Engine.regs[GENI_SE_DMA_MODE_EN / 4U] = 1U;
    Engine.regs[GENI_SE_FW_REVISION_RO / 4U] = 1U << 8;      /* protocol SPI */
    Engine.regs[GENI_SE_HW_PARAM_0 / 4U] = (32U << 24) | (16U << 16);
    Engine.regs[GENI_SE_HW_PARAM_1 / 4U] = (32U << 24) | (16U << 16);
    Engine.regs[GENI_SE_FORCE_DEFAULT_REG / 4U] = 0x8U;
    Engine.regs[GENI_SE_IRQ_EN / 4U] = 0x55U;
    Engine.regs[SPI_GENI_SE_LOOPBACK / 4U] = 0U;
}

static void basis_of(struct kshim_nvt_mmio *basis)
{
    memset(basis, 0, sizeof(*basis));
    basis->collected = true;
    basis->gcc_vote_addr = VOTE;
    basis->gcc_halt_addr = HALT;
    basis->gcc_rcg_addr = RCG;
    basis->gcc_vote = Engine.vote;
    basis->gcc_halt = Engine.halt;
    basis->gcc_rcg = Engine.rcg;
}

static void board_of(struct kshim_nvt_board *board)
{
    memset(board, 0, sizeof(*board));
    board->se_base = SE;
    board->se_size = KSHIM_G5_SE_SIZE;
    board->chip_select = 0U;
    board->max_hz = KSHIM_G5_SE_RATE_19P2MHZ;
}

static int run(kshim_se_bus_trial_t *t, kshim_se_bus_now now, struct kshim_nvt_mmio *basis)
{
    struct kshim_nvt_board board;
    board_of(&board);
    return kshim_se_bus_trial(read_cell, write_cell, fake_pause, now, fake_delay,
                              &Engine, basis, &board, t);
}

static void test_loopback_round_trip_hands_everything_back(void)
{
    engine_reset();
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_se_bus_trial_t t;
    assert(run(&t, fake_now, &basis) == 0);
    assert(t.attempted && !t.refused);
    assert(t.clock_claimed && t.clock.enabled_ack && t.clock.restored_ok);
    /* The lock 层6e found closed, opened exactly as 层6f measured, then handed
     * back; and the read-only mirror really did follow it. */
    assert(t.lock_before == 1U && t.fifo_lock_was_closed);
    assert(t.lock_cleared == 0U && t.fifo_lock_opened);
    assert(t.if_disable_before == 1U && t.if_disable_open == 0U && t.if_disable_opened);
    assert(t.if_disable_after == 1U);
    assert(t.lock_after == 1U && t.fifo_lock_restored);
    /* A command really ran, and the bytes came back. */
    assert(t.init_result == 0 && t.init_ok);
    assert(t.loopback_found == 0U && t.loopback_on == 1U && t.loopback_readback_on);
    assert(t.xfer_result == 0 && t.xfer_ok);
    assert(t.tx_word == 0x3412a55aU && t.rx_word == t.tx_word && t.echo_ok);
    /* CrDK clears the interrupt bits it consumed, so what we read afterwards is
     * an engine that left nothing latched -- that is a handback fact, not a
     * missed observation (the command's own completion is proven by the echo). */
    assert(t.irq_at_done == 0U);
    assert(Engine.cmd_seen && Engine.commands >= 3U);   /* CS, TXRX, CS off */
    assert(Engine.out_count == KSHIM_SE_BUS_PAYLOAD_BYTES);
    /* Handback: CrDK's 26 plus the force-default cell it writes without saving. */
    assert(t.loopback_after == t.loopback_found && t.loopback_back_to_found);
    assert(t.force_default_before == 0x8U && t.force_default_after == 0x8U &&
           t.force_default_restored);
    assert(t.mismatch_count == 0U && t.all_match);
    assert(Engine.regs[GENI_SE_FORCE_DEFAULT_REG / 4U] == 0x8U);
    assert(Engine.regs[GENI_SE_IRQ_EN / 4U] == 0x55U);
    /* The clock is back exactly as found: nothing voted, branch halted again. */
    assert(Engine.vote == 0U && Engine.halt == HALTED && t.clock.polls_at_release !=
           KSHIM_SE_CLOCK_NO_POLL);
    assert(Engine.gcc_writes >= 2U);
}

/* CrGeniInit refuses a closed FIFO interface. If the lock ever stops opening,
 * the round must say so and leave the engine alone -- not report a clean run. */
static void test_lock_that_never_opens_skips_the_engine(void)
{
    engine_reset();
    Engine.mirror_follows_lock = false;      /* the 层6d counterfactual */
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_se_bus_trial_t t;
    assert(run(&t, fake_now, &basis) == 0);
    assert(t.attempted);
    assert(t.fifo_lock_opened && !t.if_disable_opened);
    assert(!t.init_ok && !t.xfer_ok && !t.echo_ok);
    assert(!Engine.cmd_seen && Engine.commands == 0U);
    assert(t.lock_after == 1U && t.fifo_lock_restored);
    assert(t.mismatch_count == 0U);
}

/* No clock of our own -> not one write inside the engine. */
static void test_clock_we_do_not_own_means_no_engine_writes(void)
{
    engine_reset();
    Engine.vote = 1U << KSHIM_G5_GCC_WRAP4_S0_BIT;
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_se_bus_trial_t t;
    assert(run(&t, fake_now, &basis) == 0);
    assert(!t.attempted && t.refused);
    assert(t.clock.already_on && !t.clock_claimed);
    assert(Engine.se_writes == 0U && Engine.gcc_writes == 0U);
}

/* Without a clock to bound waits, CrDK's transfers would be timed by nothing. */
static void test_no_timer_means_no_transfer(void)
{
    engine_reset();
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_se_bus_trial_t t;
    assert(run(&t, NULL, &basis) == 0);
    assert(t.attempted && t.no_timer);
    assert(!t.init_ok && !t.xfer_ok);
    assert(Engine.commands == 0U);
    assert(t.lock_after == 1U && t.fifo_lock_restored && t.all_match);
}

/* Loopback requested and acknowledged, but nothing actually comes back: the
 * command still finishes, and the round has to say "no echo" instead of
 * reporting a clean transfer. */
static void test_loopback_that_does_not_echo_is_reported(void)
{
    engine_reset();
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    Engine.echo_works = false;               /* loopback on, but nothing echoes */
    kshim_se_bus_trial_t t;
    assert(run(&t, fake_now, &basis) == 0);
    assert(t.attempted && t.init_ok && t.loopback_readback_on);
    assert(t.xfer_ok);                       /* the command still completed     */
    assert(t.rx_word == 0U && !t.echo_ok);   /* but no bytes came back          */
    assert(t.mismatch_count == 0U && t.all_match);
    assert(t.lock_after == 1U);
}

static void test_export_round_trip(void)
{
    static uint8_t handoff[16384];
    engine_reset();
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_se_bus_trial_t t, again;
    assert(kshim_se_bus_snapshot(&again) == -ENODATA);
    assert(kshim_se_bus_export(handoff) == -ENODATA);

    assert(run(&t, fake_now, &basis) == 0);
    kshim_se_bus_record(&t);
    assert(kshim_se_bus_snapshot(&again) == 0);
    assert(again.echo_ok);

    assert(fdt_create_empty_tree(handoff, 16384) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_se_bus_export(handoff) == 0);
    int chosen = fdt_path_offset(handoff, "/chosen");
    int length = 0;
    const fdt32_t *cells = fdt_getprop(handoff, chosen, "kshim,se-bus-v1", &length);
    assert(cells && length > 0);
    assert(fdt32_to_cpu(cells[0]) == KSHIM_SE_BUS_EXPORT_VERSION);
    uint32_t flags = fdt32_to_cpu(cells[1]);
    assert(flags & KSHIM_SE_BUS_FLAG_ECHO_OK);
    assert(flags & KSHIM_SE_BUS_FLAG_ALL_MATCH);
    assert(flags & KSHIM_SE_BUS_FLAG_CLOCK_RESTORED);
    assert(fdt32_to_cpu(cells[34]) == 0x08004000U);     /* halt at enable: running */
    assert(fdt32_to_cpu(cells[35]) == 0x88004000U);     /* halt after release      */
    assert(flags & KSHIM_SE_BUS_FLAG_LOCK_RESTORED);
    assert(fdt32_to_cpu(cells[2]) == 0U && fdt32_to_cpu(cells[3]) == SE);
    assert(fdt32_to_cpu(cells[8]) == KSHIM_SE_BUS_MATCH_COUNT);
    assert(fdt32_to_cpu(cells[9]) == 0U);                     /* mismatch_count */
    unsigned header = 38U;
    assert(fdt32_to_cpu(cells[header]) == GENI_SE_FORCE_DEFAULT_REG);
    bool saw_loopback_cell = false, saw_dma_mode = false;
    for (unsigned i = 0; i < KSHIM_SE_BUS_MATCH_COUNT; ++i) {
        uint32_t off = fdt32_to_cpu(cells[header + i]);
        uint32_t before = fdt32_to_cpu(cells[header + KSHIM_SE_BUS_MATCH_COUNT + i]);
        uint32_t after = fdt32_to_cpu(cells[header + 2U * KSHIM_SE_BUS_MATCH_COUNT + i]);
        assert(off < 0x10000U);
        assert(before == after);          /* the whole point of the record */
        if (off == SPI_GENI_SE_LOOPBACK) { saw_loopback_cell = true; assert(before == 0U); }
        if (off == GENI_SE_DMA_MODE_EN) { saw_dma_mode = true; assert(before == 1U); }
    }
    assert(saw_loopback_cell && saw_dma_mode);
    unsigned scratch = header + 3U * KSHIM_SE_BUS_MATCH_COUNT;
    assert(fdt32_to_cpu(cells[scratch]) == GENI_SE_M_CMD0);
    assert(fdt32_to_cpu(cells[scratch + 1U]) == GENI_SE_M_CMD_CTRL_REG);
    /* Let the host-side decoder be validated against the bytes this export
     * really wrote, instead of against a hand-copied layout. */
    const char *dump = getenv("KSHIM_SE_BUS_DUMP");
    if (dump) {
        FILE *f = fopen(dump, "wb");
        if (f) { fwrite(cells, 1, (size_t)length, f); fclose(f); }
    }
    kshim_se_bus_report(&t);
}

int main(void)
{
    test_export_round_trip();          /* recorder-empty assertions must come first */
    test_loopback_round_trip_hands_everything_back();
    test_lock_that_never_opens_skips_the_engine();
    test_clock_we_do_not_own_means_no_engine_writes();
    test_no_timer_means_no_transfer();
    test_loopback_that_does_not_echo_is_reported();
    printf("tb323fu_se_bus_test: PASS\n");
    return 0;
}
