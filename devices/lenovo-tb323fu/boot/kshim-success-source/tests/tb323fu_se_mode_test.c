/* SPDX-License-Identifier: MIT */
/*
 * This is the first time the launcher writes inside a serial engine, so the
 * tests are built around two questions: did we learn something we could not
 * get any other way, and did the engine end up exactly as we found it. The fake
 * hardware is deliberately run in both directions -- FIFO follows the mode bit,
 * and FIFO refuses to follow -- because the round exists to find out which one
 * this silicon does, and a test that only models the pleasant answer would prove
 * nothing about the restore.
 */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_se_clock.h>
#include <tb323fu_se_mode.h>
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
#define DMA_AT      (SE_BASE + KSHIM_G5_SE_DMA_MODE_EN)
#define IFDIS_AT    (SE_BASE + KSHIM_G5_SE_IF_DISABLE_RO)
#define HALTED_HALT 0x88004000U
#define RUNNING_HALT 0x08004000U

static uint32_t FakeVote, FakeHalt, FakeRcg, FakeDma, FakeIfdis;
static unsigned FakeVoteWrites, FakeSeWrites, FakePauses, FakeAckAfter, FakeSetAt;
static bool FifoFollowsMode;

static uint32_t fake_read(uint64_t address, void *context)
{
    (void)context;
    if (address == VOTE_AT) return FakeVote;
    if (address == HALT_AT) return FakeHalt;
    if (address == RCG_AT) return FakeRcg;
    if (address == DMA_AT) return FakeDma;
    if (address == IFDIS_AT) return FakeIfdis;
    return 0U;
}

static void hardware_update(void)
{
    if (FakeVote & SE0_MASK) {
        if (FakePauses >= FakeSetAt + FakeAckAfter) { FakeHalt &= ~HALT_MASK; FakeRcg &= ~HALT_MASK; }
    } else {
        FakeHalt |= HALT_MASK; FakeRcg |= HALT_MASK;
    }
}

static void fake_write(uint64_t address, uint32_t value, void *context)
{
    (void)context;
    if (address == VOTE_AT) {
        ++FakeVoteWrites;
        FakeVote = value;
        if (value & SE0_MASK) FakeSetAt = FakePauses;
        hardware_update();
        return;
    }
    if (address == DMA_AT) {
        ++FakeSeWrites;
        FakeDma = value;
        /* The fake's only FIFO model: a follow-the-mode engine mirrors bit 0 of
         * 0x258 into 0x64, a stubborn one leaves 0x64 alone. */
        if (FifoFollowsMode) FakeIfdis = (value & 1U) ? 1U : 0U;
        hardware_update();
        return;
    }
    /* Any other engine address would be a write we never authorised. */
    if (address >= SE_BASE && address < SE_BASE + 0x4000) ++FakeSeWrites;
}

static void fake_pause(void *context)
{
    (void)context;
    ++FakePauses;
    hardware_update();
}

static void fake_reset(unsigned ack_after, bool fifo_follows)
{
    FakeVote = 0U; FakeHalt = HALTED_HALT; FakeRcg = 0x80000000U;
    FakeDma = 1U; FakeIfdis = 1U;
    FakeVoteWrites = FakeSeWrites = FakePauses = FakeSetAt = 0U;
    FakeAckAfter = ack_after; FifoFollowsMode = fifo_follows;
}

static void gcc_basis(struct kshim_nvt_mmio *basis)
{
    memset(basis, 0, sizeof(*basis));
    basis->collected = true;
    basis->gcc_vote_addr = VOTE_AT;
    basis->gcc_halt_addr = HALT_AT;
    basis->gcc_rcg_addr = RCG_AT;
    basis->gcc_halt = HALTED_HALT;
}

/* A 层6c reading of this boot: the engine was seen, and these were its cells. */
static void se_basis(kshim_se_observe_t *basis, uint32_t dma_value)
{
    memset(basis, 0, sizeof(*basis));
    basis->attempted = true;
    basis->se_base = SE_BASE;
    basis->reads = 3;
    basis->offset[0] = KSHIM_G5_SE_DMA_MODE_EN;   basis->value[0] = dma_value;
    basis->offset[1] = KSHIM_G5_SE_IF_DISABLE_RO; basis->value[1] = 1U;
    basis->offset[2] = KSHIM_G5_SE_FW_REVISION_RO; basis->value[2] = 0x00000102U;
}

static void test_borrows_the_bit_and_gives_it_back(void)
{
    fake_reset(1U, true);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(p.attempted && !p.refused && p.branch_running && p.clock_claimed);
    assert(p.se_base == SE_BASE);
    assert(p.dma_before == 1U && p.dma_asked == 0U);
    assert(p.dma_readback == 0U && p.readback_match);
    /* The measurement this whole round exists for. */
    assert(p.ifdis_before == 1U && p.ifdis_while == 0U && p.fifo_cleared);
    assert(p.dma_restored == 1U && p.restored_match);
    assert(p.ifdis_after == 1U && p.fifo_restored);
    assert(p.polls_at_ack == 1U);
    /* Two engine writes only -- the clear and the return -- and the clock is back. */
    assert(FakeSeWrites == 2U && FakeDma == 1U && FakeIfdis == 1U);
    assert(FakeVoteWrites == 2U && FakeVote == 0U && FakeHalt == HALTED_HALT);
}

static void test_fifo_that_stays_disabled_is_reported_not_hidden(void)
{
    fake_reset(1U, false);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(p.attempted && !p.refused);
    assert(p.dma_readback == 0U && p.readback_match);
    assert(!p.fifo_cleared && p.ifdis_while == 1U);
    /* Even on a "no", the engine is left exactly as found. */
    assert(p.restored_match && p.fifo_restored);
    assert(FakeDma == 1U && FakeIfdis == 1U && FakeSeWrites == 2U);
}

static void test_cell_that_moved_is_never_written(void)
{
    /* Our reading says DMA mode is on; the cell now says something else, so a
     * driver we did not see is in charge of this engine. */
    fake_reset(1U, true);
    FakeDma = 0x100U;
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(!p.attempted && p.refused && p.branch_running);
    assert(FakeSeWrites == 0U && FakeDma == 0x100U && FakeIfdis == 1U);
    assert(p.polls_at_ack == 1U);
    assert(FakeVoteWrites == 2U && FakeVote == 0U && FakeHalt == HALTED_HALT);
}

static void test_unpowered_engine_gets_no_writes(void)
{
    fake_reset(99999U, true);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(!p.attempted && p.refused && !p.branch_running);
    assert(FakeSeWrites == 0U && FakeDma == 1U);
    assert(FakeVoteWrites == 2U && FakeVote == 0U);
}

static void test_no_engine_reading_means_no_writes_at_all(void)
{
    fake_reset(1U, true);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    kshim_se_mode_probe_t p;
    /* No 层6c reading: not even a clock write is justified. */
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, NULL, &p) == 0);
    assert(!p.attempted && p.refused && !p.clock_claimed);
    assert(FakeSeWrites == 0U && FakeVoteWrites == 0U);
    se_basis(&seen, 0U);          /* engine seen, but not in DMA mode */
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(!p.attempted && p.refused);
    assert(FakeSeWrites == 0U && FakeVoteWrites == 0U);
    assert(kshim_se_mode_probe(fake_read, fake_write, NULL, NULL, NULL, NULL, NULL) == -EINVAL);
}

static void test_export_round_trip(void)
{
    static uint8_t handoff[8192];
    fake_reset(1U, true);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U);
    kshim_se_mode_probe_t p, again;
    assert(kshim_se_mode_snapshot(&again) == -ENODATA);
    assert(kshim_se_mode_export(handoff) == -ENODATA);

    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    kshim_se_mode_record(&p);
    assert(kshim_se_mode_snapshot(&again) == 0);
    assert(again.dma_asked == 0U);

    assert(fdt_create_empty_tree(handoff, 8192) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_se_mode_export(handoff) == 0);
    int chosen = fdt_path_offset(handoff, "/chosen");
    int length = 0;
    const fdt32_t *cells = fdt_getprop(handoff, chosen, "kshim,se-mode-v1", &length);
    assert(cells && length == 12 * 4);
    assert(fdt32_to_cpu(cells[0]) == KSHIM_SE_MODE_EXPORT_VERSION);
    assert(fdt32_to_cpu(cells[1]) == (KSHIM_SE_MODE_FLAG_ATTEMPTED |
                                      KSHIM_SE_MODE_FLAG_CLOCK_CLAIMED |
                                      KSHIM_SE_MODE_FLAG_BRANCH_RUNNING |
                                      KSHIM_SE_MODE_FLAG_READBACK |
                                      KSHIM_SE_MODE_FLAG_RESTORED |
                                      KSHIM_SE_MODE_FLAG_FIFO_CLEARED |
                                      KSHIM_SE_MODE_FLAG_FIFO_RESTORED));
    assert(fdt32_to_cpu(cells[3]) == 0x01A80000U);
    assert(fdt32_to_cpu(cells[4]) == 1U);          /* dma before */
    assert(fdt32_to_cpu(cells[5]) == 0U);          /* asked     */
    assert(fdt32_to_cpu(cells[6]) == 0U);          /* read back */
    assert(fdt32_to_cpu(cells[7]) == 1U);          /* restored  */
    assert(fdt32_to_cpu(cells[8]) == 1U);          /* 0x64 before */
    assert(fdt32_to_cpu(cells[9]) == 0U);          /* 0x64 while   */
    assert(fdt32_to_cpu(cells[10]) == 1U);         /* 0x64 after   */
    assert(fdt32_to_cpu(cells[11]) == 1U);         /* polls_at_ack */
    kshim_se_mode_report(&p);
}

int main(void)
{
    /* The recorder is process-static, so the "nothing recorded yet" assertions
     * have to run before anything is probed. */
    test_export_round_trip();
    test_borrows_the_bit_and_gives_it_back();
    test_fifo_that_stays_disabled_is_reported_not_hidden();
    test_cell_that_moved_is_never_written();
    test_unpowered_engine_gets_no_writes();
    test_no_engine_reading_means_no_writes_at_all();
    printf("tb323fu_se_mode_test: PASS\n");
    return 0;
}
