/* SPDX-License-Identifier: MIT */
/*
 * The clock round is written against a register map transcribed from another
 * source tree, so the tests hold the promise rather than the numbers: the
 * launcher may set one bit in one cell, it must report whether the branch
 * answered and how long that took, and whatever happened the cell has to end
 * up holding the value it was found with.
 *
 * The fake answers the way this board was *measured* to answer (层6b on
 * hardware): voting bit 26 in the vote register does not make bit 26 show up in
 * the branch's halt register -- it makes **bit 31 clear** (0 == running), and so
 * does the parent rcg's halt_ctl. A fake that mirrored the vote bit instead
 * would have passed the first version of this round and been wrong on silicon.
 */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_se_clock.h>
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
/* What round five actually read on this board: branch halted (bit 31 set, with
 * bits 27 and 14 constant) and the parent rcg halted with TCXO selected. */
#define HALTED_HALT 0x88004000U
#define RUNNING_HALT 0x08004000U
#define HALTED_RCG  0x80000000U
#define RUNNING_RCG 0x00000000U

static uint32_t FakeVote, FakeHalt, FakeRcg;
static unsigned FakeWrites, FakeDrops, FakePauses;
static unsigned FakeAckAfter, FakeClearAfter;   /* polls the fake hardware takes */
static unsigned FakeSetAt, FakeClearedAt;       /* poll count when vote went on/off */

static void hardware_update(void)
{
    if (FakeVote & SE0_MASK) {
        if (FakePauses >= FakeSetAt + FakeAckAfter) { FakeHalt &= ~HALT_MASK; FakeRcg &= ~HALT_MASK; }
    } else {
        if (FakePauses >= FakeClearedAt + FakeClearAfter) { FakeHalt |= HALT_MASK; FakeRcg |= HALT_MASK; }
    }
}

static uint32_t fake_read(uint64_t address, void *context)
{
    (void)context;
    if (address == VOTE_AT) return FakeVote;
    if (address == HALT_AT) return FakeHalt;
    if (address == RCG_AT) return FakeRcg;
    return 0U;      /* an unmapped cell, as a bus fault would present it */
}

static void fake_write(uint64_t address, uint32_t value, void *context)
{
    (void)context;
    ++FakeWrites;
    if (address != VOTE_AT) return;      /* nothing else may be written at all */
    if (FakeDrops) { --FakeDrops; return; }   /* a write that does not stick */
    FakeVote = value;
    if (value & SE0_MASK) FakeSetAt = FakePauses; else FakeClearedAt = FakePauses;
    hardware_update();
}

static void fake_pause(void *context)
{
    (void)context;
    ++FakePauses;
    hardware_update();
}

/* A basis exactly like the one round five published on this board. */
static void basis_reset(struct kshim_nvt_mmio *basis)
{
    memset(basis, 0, sizeof(*basis));
    basis->collected = true;
    basis->gcc_vote_addr = VOTE_AT;
    basis->gcc_halt_addr = HALT_AT;
    basis->gcc_rcg_addr = RCG_AT;
    basis->gcc_vote = 0x00000000U;
    basis->gcc_halt = HALTED_HALT;
    basis->gcc_rcg = HALTED_RCG;
}

static void fake_reset(unsigned ack_after, unsigned clear_after)
{
    FakeVote = 0U; FakeHalt = HALTED_HALT; FakeRcg = HALTED_RCG;
    FakeWrites = FakeDrops = FakePauses = 0U;
    FakeSetAt = FakeClearedAt = 0U;
    FakeAckAfter = ack_after; FakeClearAfter = clear_after;
}

static void test_claim_answers_and_is_released(void)
{
    fake_reset(1U, 0U);
    struct kshim_nvt_mmio basis;
    basis_reset(&basis);
    kshim_se_clock_probe_t probe;
    assert(kshim_se_clock_probe(fake_read, fake_write, fake_pause, NULL, &basis, &probe) == 0);
    assert(probe.attempted && !probe.already_on && !probe.already_running && !probe.bad_addr);
    assert(probe.enabled_ack && probe.ack_cleared && probe.restored_ok);
    assert(!probe.vote_mismatch);
    assert(probe.bit == KSHIM_G5_GCC_WRAP4_S0_BIT);
    /* The answer is the classic halt flag, not our own vote bit. */
    assert(probe.status_bit == KSHIM_G5_GCC_BRANCH_HALT_BIT);
    assert(probe.vote_addr == VOTE_AT && probe.halt_addr == HALT_AT && probe.rcg_addr == RCG_AT);
    assert(probe.vote_before == 0U && probe.vote_asked == SE0_MASK && probe.vote_after == SE0_MASK);
    assert(probe.halt_at_enable == HALTED_HALT);
    assert(probe.polls_at_ack == 1U && probe.polls_at_release == 1U);
    assert(probe.halt_after_restore == HALTED_HALT);
    /* The parent we never write comes up with the branch and goes back down. */
    assert(probe.rcg_before == HALTED_RCG && probe.rcg_at_ack == RUNNING_RCG);
    assert(probe.rcg_after == HALTED_RCG);
    /* The promise: one vote cell, one bit, and everything ends where it began. */
    assert(FakeVote == 0U && FakeHalt == HALTED_HALT && FakeRcg == HALTED_RCG);
    assert(FakeWrites == 2U);
}

static void test_slow_branch_is_waited_for_not_guessed(void)
{
    /* 层6b read this board's shape: the branch was still answering after the
     * first round's 3.2 ms budget. A 200-poll answer (10 ms) must be caught,
     * and the numbers must be published, because R3 has to know how long to
     * wait before it touches the serial engine. */
    fake_reset(200U, 5U);
    struct kshim_nvt_mmio basis;
    basis_reset(&basis);
    kshim_se_clock_probe_t probe;
    assert(kshim_se_clock_probe(fake_read, fake_write, fake_pause, NULL, &basis, &probe) == 0);
    assert(probe.enabled_ack && probe.ack_cleared && probe.restored_ok);
    assert(probe.polls_at_ack == 200U);
    assert(probe.polls_at_release == 205U);
    /* Right after the restore the branch is still up -- that is the honest
     * reading, and it is why the release loop exists at all. */
    assert(probe.halt_after_restore == RUNNING_HALT);
    assert(probe.polls <= 2U * KSHIM_SE_CLOCK_POLL_LIMIT);
    assert(FakeVote == 0U && FakeHalt == HALTED_HALT && FakeRcg == HALTED_RCG);
}

static void test_branch_that_never_answers_is_still_released(void)
{
    fake_reset(99999U, 0U);
    struct kshim_nvt_mmio basis;
    basis_reset(&basis);
    kshim_se_clock_probe_t probe;
    assert(kshim_se_clock_probe(fake_read, fake_write, fake_pause, NULL, &basis, &probe) == 0);
    assert(probe.attempted && !probe.enabled_ack);
    assert(probe.ack_cleared && probe.restored_ok);
    assert(probe.polls == KSHIM_SE_CLOCK_POLL_LIMIT);
    assert(probe.polls_at_ack == KSHIM_SE_CLOCK_NO_POLL);
    /* Never acked means never read the parent while it was up. */
    assert(probe.rcg_at_ack == KSHIM_SE_CLOCK_NO_POLL);
    assert(probe.halt_seen == HALTED_HALT);
    assert(FakeVote == 0U && FakeHalt == HALTED_HALT && FakeRcg == HALTED_RCG);
    assert(FakeWrites == 2U);
}

static void test_already_voted_branch_is_never_written(void)
{
    /* A set vote bit means somebody else asked for this clock. Pulling it out
     * from under them is not ours to do. */
    fake_reset(1U, 0U);
    FakeVote = SE0_MASK; FakeHalt = RUNNING_HALT; FakeRcg = RUNNING_RCG;
    struct kshim_nvt_mmio basis;
    basis_reset(&basis);
    basis.gcc_vote = SE0_MASK;
    basis.gcc_halt = RUNNING_HALT;
    basis.gcc_rcg = RUNNING_RCG;
    kshim_se_clock_probe_t probe;
    assert(kshim_se_clock_probe(fake_read, fake_write, fake_pause, NULL, &basis, &probe) == 0);
    assert(probe.attempted && probe.already_on && probe.restored_ok);
    assert(!probe.enabled_ack && !probe.vote_mismatch);
    assert(probe.polls == 0U);
    assert(FakeWrites == 0U);
    assert(FakeVote == SE0_MASK && FakeHalt == RUNNING_HALT);
}

static void test_already_running_branch_is_never_written(void)
{
    /* The status register says the branch is up even though our vote bit is
     * clear -- another child of this wrap is holding the parent running. We do
     * not know whose vote it is, so "put it back" has no meaning here: no
     * writes at all. */
    fake_reset(1U, 0U);
    struct kshim_nvt_mmio basis;
    basis_reset(&basis);
    basis.gcc_halt = RUNNING_HALT;
    kshim_se_clock_probe_t probe;
    assert(kshim_se_clock_probe(fake_read, fake_write, fake_pause, NULL, &basis, &probe) == 0);
    assert(probe.attempted && probe.already_running && !probe.already_on);
    assert(probe.restored_ok && probe.polls == 0U);
    assert(FakeWrites == 0U && FakeVote == 0U && FakeHalt == HALTED_HALT);
}

static void test_snapshot_out_of_the_table_is_refused(void)
{
    fake_reset(1U, 0U);
    struct kshim_nvt_mmio basis;
    basis_reset(&basis);
    basis.gcc_vote_addr = VOTE_AT - 0x100000U;   /* the firmware-tree trap */
    kshim_se_clock_probe_t probe;
    assert(kshim_se_clock_probe(fake_read, fake_write, fake_pause, NULL, &basis, &probe) == 0);
    assert(probe.attempted && probe.bad_addr && probe.restored_ok);
    assert(!probe.enabled_ack && !probe.already_on);
    assert(FakeWrites == 0U && FakeVote == 0U && FakeHalt == HALTED_HALT);
}

static void test_no_measurement_means_no_writes(void)
{
    fake_reset(1U, 0U);
    kshim_se_clock_probe_t probe;
    assert(kshim_se_clock_probe(fake_read, fake_write, fake_pause, NULL, NULL, &probe) == 0);
    assert(!probe.attempted);
    assert(FakeWrites == 0U && FakeVote == 0U);
    assert(kshim_se_clock_probe(fake_read, fake_write, NULL, NULL, NULL, NULL) == -EINVAL);
}

static void test_write_that_does_not_take_is_reported(void)
{
    fake_reset(1U, 0U);
    FakeDrops = 1;                     /* the enable write is swallowed */
    struct kshim_nvt_mmio basis;
    basis_reset(&basis);
    kshim_se_clock_probe_t probe;
    assert(kshim_se_clock_probe(fake_read, fake_write, fake_pause, NULL, &basis, &probe) == 0);
    assert(probe.vote_mismatch && !probe.enabled_ack);
    assert(probe.vote_after == 0U);
    assert(probe.polls_at_ack == KSHIM_SE_CLOCK_NO_POLL);
    /* The restore is still issued and the cell still ends where it began. */
    assert(probe.ack_cleared && probe.restored_ok);
    assert(FakeWrites == 2U && FakeVote == 0U && FakeHalt == HALTED_HALT);
}

static void test_export_round_trip(void)
{
    static uint8_t handoff[8192];
    fake_reset(1U, 0U);
    struct kshim_nvt_mmio basis;
    basis_reset(&basis);
    kshim_se_clock_probe_t probe, again;
    assert(kshim_se_clock_snapshot(&again) == -ENODATA);
    assert(kshim_se_clock_export(handoff) == -ENODATA);

    assert(kshim_se_clock_probe(fake_read, fake_write, fake_pause, NULL, &basis, &probe) == 0);
    kshim_se_clock_record(&probe);
    assert(kshim_se_clock_snapshot(&again) == 0);
    assert(again.vote_asked == SE0_MASK);

    assert(fdt_create_empty_tree(handoff, 8192) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_se_clock_export(handoff) == 0);
    int chosen = fdt_path_offset(handoff, "/chosen");
    int length = 0;
    const fdt32_t *cells = fdt_getprop(handoff, chosen, "kshim,se-clk-v2", &length);
    assert(cells && length == 20 * 4);
    assert(fdt32_to_cpu(cells[0]) == KSHIM_SE_CLOCK_EXPORT_VERSION);
    assert(fdt32_to_cpu(cells[1]) == (KSHIM_SE_CLOCK_FLAG_ENABLED_ACK |
                                      KSHIM_SE_CLOCK_FLAG_ACK_CLEARED |
                                      KSHIM_SE_CLOCK_FLAG_RESTORED_OK));
    assert(fdt32_to_cpu(cells[2]) == 26U);
    assert(fdt32_to_cpu(cells[3]) == 1U);                      /* total polls */
    assert(fdt32_to_cpu(cells[5]) == 0x00152018U);             /* vote addr */
    assert(fdt32_to_cpu(cells[6]) == 0x00000000U);             /* before */
    assert(fdt32_to_cpu(cells[7]) == 0x04000000U);             /* asked  */
    assert(fdt32_to_cpu(cells[8]) == 0x04000000U);             /* read back */
    assert(fdt32_to_cpu(cells[10]) == 0x001A9004U);            /* halt addr */
    assert(fdt32_to_cpu(cells[11]) == HALTED_HALT);            /* at enable */
    assert(fdt32_to_cpu(cells[12]) == HALTED_HALT);            /* seen (OR) */
    assert(fdt32_to_cpu(cells[13]) == HALTED_HALT);            /* after restore */
    assert(fdt32_to_cpu(cells[14]) == HALTED_RCG && fdt32_to_cpu(cells[15]) == HALTED_RCG);
    /* v2 appends: status bit, poll at ack, poll at release, rcg while up. */
    assert(fdt32_to_cpu(cells[16]) == 31U);
    assert(fdt32_to_cpu(cells[17]) == 1U);
    assert(fdt32_to_cpu(cells[18]) == 1U);
    assert(fdt32_to_cpu(cells[19]) == RUNNING_RCG);
    kshim_se_clock_report(&probe);
}

int main(void)
{
    /* The recorder is process-static, so the "nothing recorded yet" assertions
     * have to run before anything is probed. */
    test_export_round_trip();
    test_claim_answers_and_is_released();
    test_slow_branch_is_waited_for_not_guessed();
    test_branch_that_never_answers_is_still_released();
    test_already_voted_branch_is_never_written();
    test_already_running_branch_is_never_written();
    test_snapshot_out_of_the_table_is_refused();
    test_no_measurement_means_no_writes();
    test_write_that_does_not_take_is_reported();
    printf("tb323fu_se_clock_test: PASS\n");
    return 0;
}
