/* SPDX-License-Identifier: MIT */
/*
 * Two borrows, two returns. 层6d asked whether clearing SE_GENI_DMA_MODE_EN
 * (0x258) brings the FIFO interface back, and hardware answered no; 层6f asks the
 * sharper question -- does clearing the *writable* switch SE_FIFO_IF_DISABLE
 * (0x2008) do it? Both are poke-and-restore of one bit, and both leave the
 * engine exactly as they found it.
 *
 * The fake therefore carries two independent knobs: whether the read-only
 * status cell follows the mode bit, and whether it follows the control cell.
 * Only one of those four combinations is the truth on this board, and the test
 * suite deliberately walks all of them, because the whole point of the round is
 * to be able to tell them apart afterwards -- and to have written everything
 * back whichever one it was.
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
#define CTL_AT      (SE_BASE + KSHIM_G5_SE_FIFO_IF_DISABLE)
#define HALTED_HALT 0x88004000U
#define RUNNING_HALT 0x08004000U

static uint32_t FakeVote, FakeHalt, FakeRcg, FakeDma, FakeIfdis, FakeCtl;
static unsigned FakeVoteWrites, FakeSeWrites, FakePauses, FakeAckAfter, FakeSetAt;
static bool FifoFollowsMode, StatusFollowsCtl;

static uint32_t fake_read(uint64_t address, void *context)
{
    (void)context;
    if (address == VOTE_AT) return FakeVote;
    if (address == HALT_AT) return FakeHalt;
    if (address == RCG_AT) return FakeRcg;
    if (address == DMA_AT) return FakeDma;
    if (address == IFDIS_AT) return FakeIfdis;
    if (address == CTL_AT) return FakeCtl;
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
        if (FifoFollowsMode) FakeIfdis = (value & 1U) ? 1U : 0U;
        return;
    }
    if (address == CTL_AT) {
        ++FakeSeWrites;
        FakeCtl = value;
        if (StatusFollowsCtl) FakeIfdis = (value & 1U) ? 1U : 0U;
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

static void fake_reset(unsigned ack_after, bool follows_mode, bool follows_ctl)
{
    FakeVote = 0U; FakeHalt = HALTED_HALT; FakeRcg = 0x80000000U;
    FakeDma = 1U; FakeIfdis = 1U; FakeCtl = 1U;
    FakeVoteWrites = FakeSeWrites = FakePauses = FakeSetAt = 0U;
    FakeAckAfter = ack_after; FifoFollowsMode = follows_mode; StatusFollowsCtl = follows_ctl;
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

/* A 层6c/6e reading of this boot, including the interface-control cells. */
static void se_basis(kshim_se_observe_t *basis, uint32_t dma_value, uint32_t ctl_value,
                     unsigned entries)
{
    memset(basis, 0, sizeof(*basis));
    basis->attempted = true;
    basis->se_base = SE_BASE;
    basis->reads = entries;
    basis->offset[0] = KSHIM_G5_SE_DMA_MODE_EN;     basis->value[0] = dma_value;
    basis->offset[1] = KSHIM_G5_SE_IF_DISABLE_RO;   basis->value[1] = 1U;
    basis->offset[2] = KSHIM_G5_SE_FW_REVISION_RO;  basis->value[2] = 0x00000102U;
    if (entries > 3) {
        basis->offset[3] = KSHIM_G5_SE_FIFO_IF_DISABLE; basis->value[3] = ctl_value;
    }
}

static void test_borrows_both_bits_and_returns_them(void)
{
    /* The combination this board actually showed for 0x258 (status does not
     * follow the mode bit) plus the one 层6f is asking about (status follows
     * the writable control cell). */
    fake_reset(1U, false, true);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U, 1U, 4);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(p.attempted && !p.refused && p.branch_running && p.clock_claimed);
    assert(p.dma_before == 1U && p.dma_asked == 0U && p.dma_readback == 0U);
    assert(p.readback_match && p.restored_match);
    assert(!p.fifo_cleared && p.ifdis_while == 1U);   /* what hardware said in 层6d */
    /* The new half: the writable switch, and the status beside it. */
    assert(p.ctl_attempted && !p.ctl_skipped && !p.ctl_moved);
    assert(p.ctl_before == 1U && p.ctl_asked == 0U && p.ctl_readback == 0U);
    assert(p.ctl_readback_match && p.ctl_restored_match && p.ctl_restored == 1U);
    assert(p.ifdis_ctl_while == 0U && p.ifdis_ctl_after == 1U);
    /* Four engine writes only -- borrow and return, twice -- and everything is
     * back where it was, clock included. */
    assert(FakeSeWrites == 4U && FakeDma == 1U && FakeCtl == 1U && FakeIfdis == 1U);
    assert(FakeVoteWrites == 2U && FakeVote == 0U && FakeHalt == HALTED_HALT);
}

static void test_status_that_never_follows_is_reported(void)
{
    /* The other answer 层6f could get: the switch is writable but the status
     * stays disabled. Then PIO is not reachable this way, and the record says
     * so -- while the engine is still handed back untouched. */
    fake_reset(1U, false, false);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U, 1U, 4);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(p.ctl_attempted && p.ctl_readback_match && p.ctl_restored_match);
    assert(p.ifdis_ctl_while == 1U && p.ifdis_ctl_after == 1U);
    assert(FakeSeWrites == 4U && FakeDma == 1U && FakeCtl == 1U && FakeIfdis == 1U);
    assert(FakeVote == 0U && FakeHalt == HALTED_HALT);
}

static void test_status_that_follows_the_mode_bit_still_recorded(void)
{
    /* Kept as the v1 model so a future edit cannot silently change what the
     * 0x258 half means, even now that the second borrow follows it. */
    fake_reset(1U, true, false);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U, 1U, 4);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(p.fifo_cleared && p.ifdis_while == 0U);
    assert(p.ctl_attempted && p.ifdis_ctl_while == 1U);
    assert(FakeCtl == 1U && FakeDma == 1U && FakeIfdis == 1U);
}

static void test_control_cell_that_moved_is_not_written(void)
{
    fake_reset(1U, false, true);
    FakeCtl = 0x10U;                    /* the cell moved since this boot read it */
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U, 1U, 4);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(p.attempted && p.ctl_moved && !p.ctl_attempted && !p.ctl_skipped);
    assert(FakeCtl == 0x10U);
    assert(FakeSeWrites == 2U && FakeDma == 1U);   /* only the 0x258 borrow */
    assert(p.ifdis_ctl_while == 0U && p.ifdis_ctl_after == 0U);   /* never read it */
    assert(FakeVote == 0U && FakeHalt == HALTED_HALT);
}

static void test_control_already_open_is_left_alone(void)
{
    fake_reset(1U, false, true);
    FakeCtl = 0U;                       /* open in hardware *and* in this boot's reading */
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U, 0U, 4);         /* this boot saw the switch already open */
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(p.ctl_skipped && !p.ctl_attempted && !p.ctl_moved);
    assert(FakeSeWrites == 2U && FakeCtl == 0U);   /* left exactly as found */
    assert(p.attempted && p.restored_match);
}

static void test_missing_control_basis_skips_only_that_half(void)
{
    /* An older runtime's engine reading (no 0x2008 cell): the 0x258 borrow still
     * runs, the switch is left exactly as it is. */
    fake_reset(1U, false, true);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U, 0U, 3);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(p.attempted && p.ctl_skipped && !p.ctl_attempted);
    assert(FakeSeWrites == 2U && FakeCtl == 1U && FakeDma == 1U);
}

static void test_cell_that_moved_is_never_written(void)
{
    fake_reset(1U, false, true);
    FakeDma = 0x100U;                   /* 0x258 moved: nobody gets written */
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U, 1U, 4);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(!p.attempted && p.refused && p.branch_running);
    assert(!p.ctl_attempted && !p.ctl_skipped && !p.ctl_moved);
    assert(FakeSeWrites == 0U && FakeDma == 0x100U && FakeCtl == 1U);
    assert(FakeVoteWrites == 2U && FakeVote == 0U && FakeHalt == HALTED_HALT);
}

static void test_unpowered_engine_gets_no_writes(void)
{
    fake_reset(99999U, false, true);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U, 1U, 4);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(!p.attempted && p.refused && !p.branch_running && !p.ctl_attempted);
    assert(FakeSeWrites == 0U && FakeDma == 1U && FakeCtl == 1U);
    assert(FakeVoteWrites == 2U && FakeVote == 0U);
}

static void test_no_engine_reading_means_no_writes_at_all(void)
{
    fake_reset(1U, false, true);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    kshim_se_mode_probe_t p;
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, NULL, &p) == 0);
    assert(!p.attempted && p.refused && !p.clock_claimed);
    assert(FakeSeWrites == 0U && FakeVoteWrites == 0U);
    se_basis(&seen, 0U, 1U, 4);         /* engine seen, but not in DMA mode */
    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    assert(!p.attempted && p.refused);
    assert(FakeSeWrites == 0U && FakeVoteWrites == 0U);
    assert(kshim_se_mode_probe(fake_read, fake_write, NULL, NULL, NULL, NULL, NULL) == -EINVAL);
}

static void test_export_round_trip(void)
{
    static uint8_t handoff[8192];
    fake_reset(1U, false, true);
    struct kshim_nvt_mmio gcc;
    kshim_se_observe_t seen;
    gcc_basis(&gcc);
    se_basis(&seen, 1U, 1U, 4);
    kshim_se_mode_probe_t p, again;
    assert(kshim_se_mode_snapshot(&again) == -ENODATA);
    assert(kshim_se_mode_export(handoff) == -ENODATA);

    assert(kshim_se_mode_probe(fake_read, fake_write, fake_pause, NULL, &gcc, &seen, &p) == 0);
    kshim_se_mode_record(&p);
    assert(kshim_se_mode_snapshot(&again) == 0);
    assert(again.ctl_asked == 0U);

    assert(fdt_create_empty_tree(handoff, 8192) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_se_mode_export(handoff) == 0);
    int chosen = fdt_path_offset(handoff, "/chosen");
    int length = 0;
    const fdt32_t *cells = fdt_getprop(handoff, chosen, "kshim,se-mode-v2", &length);
    assert(cells && length == 18 * 4);
    assert(fdt32_to_cpu(cells[0]) == KSHIM_SE_MODE_EXPORT_VERSION);
    assert(fdt32_to_cpu(cells[1]) == (KSHIM_SE_MODE_FLAG_ATTEMPTED |
                                      KSHIM_SE_MODE_FLAG_CLOCK_CLAIMED |
                                      KSHIM_SE_MODE_FLAG_BRANCH_RUNNING |
                                      KSHIM_SE_MODE_FLAG_READBACK |
                                      KSHIM_SE_MODE_FLAG_RESTORED |
                                      KSHIM_SE_MODE_FLAG_FIFO_RESTORED |
                                      KSHIM_SE_MODE_FLAG_CTL_ATTEMPTED |
                                      KSHIM_SE_MODE_FLAG_CTL_READBACK |
                                      KSHIM_SE_MODE_FLAG_CTL_RESTORED |
                                      KSHIM_SE_MODE_FLAG_CTL_FIFO_OPEN));
    assert(fdt32_to_cpu(cells[4]) == 1U);           /* 0x258 before   */
    assert(fdt32_to_cpu(cells[7]) == 1U);           /* 0x258 restored */
    assert(fdt32_to_cpu(cells[9]) == 1U);           /* 0x64 while 0x258 was clear */
    assert(fdt32_to_cpu(cells[11]) == 1U);          /* polls_at_ack   */
    /* v2 appends the switch itself and the status watched around it. */
    assert(fdt32_to_cpu(cells[12]) == 1U);          /* 0x2008 before  */
    assert(fdt32_to_cpu(cells[13]) == 0U);          /* asked          */
    assert(fdt32_to_cpu(cells[14]) == 0U);          /* read back      */
    assert(fdt32_to_cpu(cells[15]) == 1U);          /* restored       */
    assert(fdt32_to_cpu(cells[16]) == 0U);          /* 0x64 while     */
    assert(fdt32_to_cpu(cells[17]) == 1U);          /* 0x64 after     */
    kshim_se_mode_report(&p);
}

int main(void)
{
    /* The recorder is process-static, so the "nothing recorded yet" assertions
     * have to run before anything is probed. */
    test_export_round_trip();
    test_borrows_both_bits_and_returns_them();
    test_status_that_never_follows_is_reported();
    test_status_that_follows_the_mode_bit_still_recorded();
    test_control_cell_that_moved_is_not_written();
    test_control_already_open_is_left_alone();
    test_missing_control_basis_skips_only_that_half();
    test_cell_that_moved_is_never_written();
    test_unpowered_engine_gets_no_writes();
    test_no_engine_reading_means_no_writes_at_all();
    printf("tb323fu_se_mode_test: PASS\n");
    return 0;
}
