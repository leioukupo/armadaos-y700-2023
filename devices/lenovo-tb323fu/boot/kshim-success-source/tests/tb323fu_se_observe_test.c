/* SPDX-License-Identifier: MIT */
/*
 * What these tests are really checking is a permission, not a value: the
 * launcher may look inside the serial engine only while that engine's own
 * status register says it is powered, and it may never write a word there.
 * Reading an unclocked GENI block can hang the bus on this family, so "we
 * claimed the clock and it never answered" has to end with the engine untouched
 * and the vote withdrawn -- and the fake counts engine reads precisely so that
 * claim can be tested rather than asserted in a comment.
 */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_se_clock.h>
#include <tb323fu_se_observe.h>
#include <touch_nvt.h>

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SE0_MASK    (1U << KSHIM_G5_GCC_WRAP4_S0_BIT)
#define HALT_MASK   (1U << KSHIM_G5_GCC_BRANCH_HALT_BIT)
#define VOTE_AT     (KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_VOTE_REG)
#define HALT_AT     (KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_HALT)
#define RCG_AT      (KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_RCG)
#define SE_BASE     0x01A80000ULL
#define SE_SIZE     0x4000ULL
#define HALTED_HALT 0x88004000U
#define RUNNING_HALT 0x08004000U
#define HALTED_RCG  0x80000000U
/* What a QUPv3-family SE is expected to answer; the fake hands these back so
 * the test can assert the decoder will see the right cell at the right offset. */
#define FAKE_FW_REV 0x00000302U
#define FAKE_DMA_OFF 0x00000000U

static const uint32_t Offsets[KSHIM_SE_OBS_COUNT] = {
    KSHIM_G5_SE_GENERAL_CFG, KSHIM_G5_SE_GENI_STATUS, KSHIM_G5_SE_CLK_CTRL_RO,
    KSHIM_G5_SE_IF_DISABLE_RO, KSHIM_G5_SE_FW_REVISION_RO, KSHIM_G5_SE_SPI_CPHA,
    KSHIM_G5_SE_SPI_CPOL, KSHIM_G5_SE_DMA_MODE_EN, KSHIM_G5_SE_SPI_WORD_LEN,
    KSHIM_G5_SE_M_CMD_CTRL, KSHIM_G5_SE_M_IRQ_STATUS, KSHIM_G5_SE_S_CMD_CTRL,
    KSHIM_G5_SE_S_IRQ_STATUS, KSHIM_G5_SE_TX_FIFO_STATUS, KSHIM_G5_SE_RX_FIFO_STATUS,
    KSHIM_G5_SE_M_FW_REVISION, KSHIM_G5_SE_CLK_CTRL, KSHIM_G5_SE_DMA_IF_EN,
    KSHIM_G5_SE_FIFO_IF_DISABLE,
};

static uint32_t FakeVote, FakeHalt, FakeRcg;
static unsigned FakeWrites, FakePauses, FakeAckAfter, FakeSetAt;
static unsigned EngineReads, EngineWrites;

static uint32_t fake_read(uint64_t address, void *context)
{
    (void)context;
    if (address == VOTE_AT) return FakeVote;
    if (address == HALT_AT) return FakeHalt;
    if (address == RCG_AT) return FakeRcg;
    if (address >= SE_BASE && address < SE_BASE + SE_SIZE) {
        ++EngineReads;
        uint32_t off = (uint32_t)(address - SE_BASE);
        for (unsigned i = 0; i < KSHIM_SE_OBS_COUNT; ++i)
            if (Offsets[i] == off) return 0xAA000000U + off;
        return 0U;
    }
    return 0U;
}

static void fake_write(uint64_t address, uint32_t value, void *context)
{
    (void)context;
    ++FakeWrites;
    if (address >= SE_BASE && address < SE_BASE + SE_SIZE) { ++EngineWrites; return; }
    if (address != VOTE_AT) return;
    FakeVote = value;
    if (value & SE0_MASK) {
        FakeSetAt = FakePauses;
        if (FakeAckAfter == 0U) { FakeHalt &= ~HALT_MASK; FakeRcg &= ~HALT_MASK; }
    } else {
        FakeHalt |= HALT_MASK; FakeRcg |= HALT_MASK;
    }
}

static void fake_pause(void *context)
{
    (void)context;
    ++FakePauses;
    if ((FakeVote & SE0_MASK) && FakePauses >= FakeSetAt + FakeAckAfter) {
        FakeHalt &= ~HALT_MASK; FakeRcg &= ~HALT_MASK;
    }
}

static void fake_reset(unsigned ack_after)
{
    FakeVote = 0U; FakeHalt = HALTED_HALT; FakeRcg = HALTED_RCG;
    FakeWrites = FakePauses = FakeSetAt = 0U;
    FakeAckAfter = ack_after;
    EngineReads = EngineWrites = 0U;
}

static void basis_reset(struct kshim_nvt_mmio *basis)
{
    memset(basis, 0, sizeof(*basis));
    basis->collected = true;
    basis->gcc_vote_addr = VOTE_AT;
    basis->gcc_halt_addr = HALT_AT;
    basis->gcc_rcg_addr = RCG_AT;
    basis->gcc_halt = HALTED_HALT;
    basis->gcc_rcg = HALTED_RCG;
}

static void board_reset(struct kshim_nvt_board *board)
{
    memset(board, 0, sizeof(*board));
    board->se_base = SE_BASE;
    board->se_size = SE_SIZE;
}

static void test_reads_only_while_the_engine_is_powered(void)
{
    fake_reset(1U);
    struct kshim_nvt_mmio basis;
    struct kshim_nvt_board board;
    basis_reset(&basis);
    board_reset(&board);
    kshim_se_observe_t obs;
    assert(kshim_se_observe(fake_read, fake_write, fake_pause, NULL, &basis, &board, &obs) == 0);
    assert(obs.attempted && obs.branch_running && !obs.no_reads && !obs.bad_se);
    assert(obs.reads == KSHIM_SE_OBS_COUNT);
    assert(obs.se_base == SE_BASE);
    assert(obs.clock.claimed && obs.clock.enabled_ack && obs.clock.ack_cleared);
    assert(obs.clock.restored_ok && obs.clock.polls_at_ack == 1U);
    /* The status word that authorised the reads is the branch's own halt cell. */
    assert(obs.halt_at_read == RUNNING_HALT);
    for (unsigned i = 0; i < KSHIM_SE_OBS_COUNT; ++i) {
        assert(obs.offset[i] == Offsets[i]);
        assert(obs.value[i] == (0xAA000000U + Offsets[i]));
    }
    /* And the two promises: the engine was never written, and the clock is back. */
    assert(EngineWrites == 0U);
    assert(FakeVote == 0U && FakeHalt == HALTED_HALT && FakeRcg == HALTED_RCG);
    assert(FakeWrites == 2U);
}

static void test_unpowered_engine_is_never_read(void)
{
    /* The claim took but the branch says it is still gated. Then the correct
     * behaviour is to touch nothing inside the engine and hand the vote back --
     * a load from an ungated GENI block is a bus-hang risk, not a diagnostic. */
    fake_reset(99999U);
    struct kshim_nvt_mmio basis;
    struct kshim_nvt_board board;
    basis_reset(&basis);
    board_reset(&board);
    kshim_se_observe_t obs;
    assert(kshim_se_observe(fake_read, fake_write, fake_pause, NULL, &basis, &board, &obs) == 0);
    assert(!obs.attempted && obs.no_reads && !obs.branch_running);
    assert(obs.reads == 0U && EngineReads == 0U && EngineWrites == 0U);
    assert(obs.clock.claimed && !obs.clock.enabled_ack && obs.clock.ack_cleared);
    assert(obs.clock.polls == KSHIM_SE_CLOCK_POLL_LIMIT);
    assert(FakeVote == 0U && FakeHalt == HALTED_HALT && FakeRcg == HALTED_RCG);
    assert(FakeWrites == 2U);
}

static void test_powered_by_someone_else_is_read_without_voting(void)
{
    /* The claim's preflight refuses to write (this boot already saw the branch
     * running), but the engine is powered, so reading it is safe and is still
     * the information the panel round needs. Not one vote write must happen. */
    fake_reset(0U);
    FakeHalt = RUNNING_HALT; FakeRcg = 0U;
    struct kshim_nvt_mmio basis;
    struct kshim_nvt_board board;
    basis_reset(&basis);
    basis.gcc_halt = RUNNING_HALT;
    board_reset(&board);
    kshim_se_observe_t obs;
    assert(kshim_se_observe(fake_read, fake_write, fake_pause, NULL, &basis, &board, &obs) == 0);
    assert(obs.attempted && obs.branch_running && obs.reads == KSHIM_SE_OBS_COUNT);
    assert(obs.clock.already_running && !obs.clock.claimed);
    assert(FakeWrites == 0U && FakeVote == 0U);
    assert(EngineWrites == 0U);
}

static void test_unusable_engine_window_refuses_reads(void)
{
    fake_reset(1U);
    struct kshim_nvt_mmio basis;
    struct kshim_nvt_board board;
    basis_reset(&basis);
    board_reset(&board);
    board.se_size = 0x100U;                  /* too small for the cells we want */
    kshim_se_observe_t obs;
    assert(kshim_se_observe(fake_read, fake_write, fake_pause, NULL, &basis, &board, &obs) == 0);
    assert(!obs.attempted && obs.no_reads && obs.bad_se && obs.branch_running);
    assert(EngineReads == 0U && EngineWrites == 0U);
    /* Refusing the reads still does not skip returning the clock. */
    assert(obs.clock.ack_cleared && obs.clock.restored_ok && FakeVote == 0U);
    assert(FakeWrites == 2U);
}

static void test_no_measurement_means_nothing_happens(void)
{
    fake_reset(1U);
    struct kshim_nvt_board board;
    board_reset(&board);
    kshim_se_observe_t obs;
    assert(kshim_se_observe(fake_read, fake_write, fake_pause, NULL, NULL, &board, &obs) == 0);
    assert(!obs.attempted && obs.no_reads && obs.reads == 0U);
    assert(!obs.clock.attempted);
    assert(FakeWrites == 0U && EngineReads == 0U && EngineWrites == 0U);
    assert(kshim_se_observe(fake_read, fake_write, NULL, NULL, NULL, NULL, NULL) == -EINVAL);
}

static void test_export_round_trip(void)
{
    static uint8_t handoff[8192];
    fake_reset(1U);
    struct kshim_nvt_mmio basis;
    struct kshim_nvt_board board;
    basis_reset(&basis);
    board_reset(&board);
    kshim_se_observe_t obs, again;
    assert(kshim_se_observe_snapshot(&again) == -ENODATA);
    assert(kshim_se_observe_export(handoff) == -ENODATA);

    assert(kshim_se_observe(fake_read, fake_write, fake_pause, NULL, &basis, &board, &obs) == 0);
    kshim_se_observe_record(&obs);
    assert(kshim_se_observe_snapshot(&again) == 0);
    assert(again.reads == KSHIM_SE_OBS_COUNT);

    assert(fdt_create_empty_tree(handoff, 8192) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_se_observe_export(handoff) == 0);
    int chosen = fdt_path_offset(handoff, "/chosen");
    int length = 0;
    const fdt32_t *cells = fdt_getprop(handoff, chosen, "kshim,se-obs-v2", &length);
    assert(cells && length == 46 * 4);
    assert(fdt32_to_cpu(cells[0]) == KSHIM_SE_OBS_EXPORT_VERSION);
    assert(fdt32_to_cpu(cells[0]) == 2U);
    assert(fdt32_to_cpu(cells[1]) == (KSHIM_SE_OBS_FLAG_CLAIMED |
                                      KSHIM_SE_OBS_FLAG_BRANCH_RUNNING));
    assert(fdt32_to_cpu(cells[2]) == 0U && fdt32_to_cpu(cells[3]) == 0x01A80000U);
    assert(fdt32_to_cpu(cells[4]) == 1U);                  /* polls_at_ack   */
    assert(fdt32_to_cpu(cells[6]) == RUNNING_HALT);        /* halt_at_read   */
    assert(fdt32_to_cpu(cells[7]) == KSHIM_SE_OBS_COUNT);  /* reads          */
    /* pairs: entry i starts at 8 + 2*i; entry 4 is the firmware revision cell */
    assert(fdt32_to_cpu(cells[8]) == KSHIM_G5_SE_GENERAL_CFG);
    assert(fdt32_to_cpu(cells[8 + 2 * 4]) == KSHIM_G5_SE_FW_REVISION_RO);
    assert(fdt32_to_cpu(cells[9 + 2 * 4]) == (0xAA000000U + KSHIM_G5_SE_FW_REVISION_RO));
    assert(fdt32_to_cpu(cells[8 + 2 * 14]) == KSHIM_G5_SE_RX_FIFO_STATUS);
    /* 层6e appends the interface-control cells; 0x2008 is the one that decides
     * whether the panel round can use the FIFOs at all. */
    assert(fdt32_to_cpu(cells[8 + 2 * 15]) == KSHIM_G5_SE_M_FW_REVISION);
    assert(fdt32_to_cpu(cells[8 + 2 * 16]) == KSHIM_G5_SE_CLK_CTRL);
    assert(fdt32_to_cpu(cells[8 + 2 * 17]) == KSHIM_G5_SE_DMA_IF_EN);
    assert(fdt32_to_cpu(cells[8 + 2 * 18]) == KSHIM_G5_SE_FIFO_IF_DISABLE);
    assert(fdt32_to_cpu(cells[9 + 2 * 18]) == (0xAA000000U + KSHIM_G5_SE_FIFO_IF_DISABLE));
    kshim_se_observe_report(&obs);
}

int main(void)
{
    /* The recorder is process-static, so the "nothing recorded yet" assertions
     * have to run before anything is observed. */
    test_export_round_trip();
    test_reads_only_while_the_engine_is_powered();
    test_unpowered_engine_is_never_read();
    test_powered_by_someone_else_is_read_without_voting();
    test_unusable_engine_window_refuses_reads();
    test_no_measurement_means_nothing_happens();
    printf("tb323fu_se_observe_test: PASS\n");
    return 0;
}
