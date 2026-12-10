/* SPDX-License-Identifier: MIT */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_se_clock.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static kshim_se_clock_probe_t SeClockProbe;
static uint32_t clk_hi32(uint64_t value) { return (uint32_t)(value >> 32); }
static uint32_t clk_lo32(uint64_t value) { return (uint32_t)(value & 0xFFFFFFFFU); }


#define SE0_MASK kshim_g5_gcc_vote_mask(KSHIM_G5_GCC_WRAP4_S0_BIT)
#define STATUS_MASK kshim_g5_gcc_vote_mask(KSHIM_G5_GCC_BRANCH_HALT_BIT)

int kshim_se_clock_claim(kshim_se_clock_reader read, kshim_se_clock_writer write,
                         kshim_se_clock_pause pause, void *context,
                         const struct kshim_nvt_mmio *basis, kshim_se_clock_probe_t *out)
{
    if (!read || !write || !out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    out->bit = KSHIM_G5_GCC_WRAP4_S0_BIT;
    out->status_bit = KSHIM_G5_GCC_BRANCH_HALT_BIT;
    out->polls_at_ack = KSHIM_SE_CLOCK_NO_POLL;
    out->polls_at_release = KSHIM_SE_CLOCK_NO_POLL;
    out->rcg_at_ack = KSHIM_SE_CLOCK_NO_POLL;   /* only read when the branch is up */
    if (!basis || !basis->collected) return 0;      /* attempted stays false */

    out->attempted = true;
    out->vote_addr = basis->gcc_vote_addr;
    out->halt_addr = basis->gcc_halt_addr;
    out->rcg_addr = basis->gcc_rcg_addr;
    out->vote_before = basis->gcc_vote;
    out->rcg_before = basis->gcc_rcg;

    /* Preflight one: the snapshot has to be pointing at the cells this round
     * was written against. If the transcription in kaanapali_hw.h moved between
     * the read round and this one, the numbers we are about to act on belong to
     * a different block, and the only safe answer is to write nothing. */
    if (out->vote_addr != KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_VOTE_REG ||
        out->halt_addr != KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_HALT ||
        out->rcg_addr != KSHIM_G5_GCC_BASE + KSHIM_G5_GCC_WRAP4_S0_RCG) {
        out->bad_addr = true;
        out->restored_ok = true;
        return 0;
    }

    /* Preflight two: we only drive a branch this boot observed as off. If the
     * bit is already set, somebody else owns it and the right move is no
     * writes -- clearing a vote we did not cast is how a serial engine gets
     * pulled out from under a boot loader that is still using it. */
    if (out->vote_before & SE0_MASK) {
        out->already_on = true;
        out->restored_ok = true;
        return 0;
    }
    /* Preflight three (层6b-fix): a branch this boot already saw running is
     * somebody else's business too, even with our own vote bit clear -- its
     * parent may be up for another child. We only drive a branch we watched
     * halted, because that is the only case where "I put it back" means
     * anything. */
    if (kshim_g5_gcc_branch_running(basis->gcc_halt)) {
        out->already_running = true;
        out->restored_ok = true;
        return 0;
    }

    uint32_t asked = out->vote_before | SE0_MASK;
    out->vote_asked = asked;
    write(out->vote_addr, asked, context);
    out->voted = true;                    /* release() now has a debt to pay */
    out->claimed = true;                  /* and this round is the one that powered it */
    out->vote_after = read(out->vote_addr, context);
    if (out->vote_after != asked) out->vote_mismatch = true;

    /* Watch the branch's own answer, which is bit 31 CLEARED -- not our vote
     * bit. Getting this wrong is the whole reason 层6b-fix exists. */
    out->polls = 0U;
    uint32_t halt = read(out->halt_addr, context);
    out->halt_at_enable = halt;
    out->halt_seen = halt;
    while (out->polls < KSHIM_SE_CLOCK_POLL_LIMIT) {
        if (kshim_g5_gcc_branch_running(halt)) {
            out->enabled_ack = true;
            out->polls_at_ack = out->polls;
            /* While it is up, look at the parent we never write: the round
             * that drives the bus needs to know the rcg comes up with the
             * branch, and how it looks when it does. */
            out->rcg_at_ack = read(out->rcg_addr, context);
            break;
        }
        if (pause) pause(context);
        ++out->polls;
        halt = read(out->halt_addr, context);
        out->halt_seen |= halt;
    }
    return 0;
}

int kshim_se_clock_release(kshim_se_clock_reader read, kshim_se_clock_writer write,
                           kshim_se_clock_pause pause, void *context,
                           kshim_se_clock_probe_t *out)
{
    if (!read || !write || !out) return -EINVAL;
    if (!out->voted) return 0;            /* we never wrote anything: nothing to undo */
    out->voted = false;

    /* Restore unconditionally -- whether or not the branch ever answered, and
     * whether or not the write took -- and then prove the branch actually went
     * back down: a clock left on across handoff is a change we do not own. */
    write(out->vote_addr, out->vote_before, context);
    uint32_t halt = read(out->halt_addr, context);
    out->halt_after_restore = halt;
    out->halt_seen |= halt;
    while (out->polls < 2U * KSHIM_SE_CLOCK_POLL_LIMIT) {
        if (!kshim_g5_gcc_branch_running(halt)) {
            out->ack_cleared = true;
            out->polls_at_release = out->polls;
            break;
        }
        if (pause) pause(context);
        ++out->polls;
        halt = read(out->halt_addr, context);
        out->halt_seen |= halt;
    }
    out->rcg_after = read(out->rcg_addr, context);
    out->restored_ok = read(out->vote_addr, context) == out->vote_before;
    return 0;
}

int kshim_se_clock_probe(kshim_se_clock_reader read, kshim_se_clock_writer write,
                         kshim_se_clock_pause pause, void *context,
                         const struct kshim_nvt_mmio *basis, kshim_se_clock_probe_t *out)
{
    int status = kshim_se_clock_claim(read, write, pause, context, basis, out);
    if (status) return status;
    /* Whether or not the branch answered, the claim is undone in the same call.
     * A round that wants to keep the clock while it works -- 层6c -- calls the
     * two halves itself instead. */
    return kshim_se_clock_release(read, write, pause, context, out);
}

void kshim_se_clock_record(const kshim_se_clock_probe_t *probe)
{
    if (!probe) return;
    SeClockProbe = *probe;
}

int kshim_se_clock_snapshot(kshim_se_clock_probe_t *probe)
{
    if (!SeClockProbe.attempted) return -ENODATA;
    if (probe) *probe = SeClockProbe;
    return 0;
}

void kshim_se_clock_report(const kshim_se_clock_probe_t *p)
{
    if (!p) return;
    printf("se clk try=%d on=%d run=%d bad=%d ack=%d clr=%d mis=%d rest=%d\n",
           (int)p->attempted, (int)p->already_on, (int)p->already_running, (int)p->bad_addr,
           (int)p->enabled_ack, (int)p->ack_cleared, (int)p->vote_mismatch,
           (int)p->restored_ok);
    printf("se clk vote %lx: %08x->%08x rb=%08x\n", (unsigned long)p->vote_addr,
           p->vote_before, p->vote_asked, p->vote_after);
    printf("se clk halt %lx: en=%08x seen=%08x off=%08x\n",
           (unsigned long)p->halt_addr, p->halt_at_enable, p->halt_seen,
           p->halt_after_restore);
    printf("se clk polls %u ack_at %u release_at %u\n", p->polls, p->polls_at_ack,
           p->polls_at_release);
    printf("se clk rcg %lx: %08x ack=%08x end=%08x\n", (unsigned long)p->rcg_addr,
           p->rcg_before, p->rcg_at_ack, p->rcg_after);
}

#define KSHIM_SE_CLOCK_CELLS 20U

int kshim_se_clock_export(void *fdt)
{
    if (!SeClockProbe.attempted) return -ENODATA;
    int chosen = fdt_path_offset(fdt, "/chosen");
    if (chosen < 0) return chosen;

    /* Frozen order (append, never reorder): version, flags, vote bit, total
     * polls, vote_addr HI/LO, vote before/asked/after, halt_addr HI/LO, halt
     * at-enable / seen(OR of every read) / after-restore, rcg before, rcg after;
     * v2 appends the status bit, the poll counts at ack and at release, and the
     * rcg read taken while the branch was up. */
    fdt32_t record[KSHIM_SE_CLOCK_CELLS];
    unsigned at = 0;
    uint32_t flags = (SeClockProbe.already_on ? KSHIM_SE_CLOCK_FLAG_ALREADY_ON : 0U) |
                     (SeClockProbe.enabled_ack ? KSHIM_SE_CLOCK_FLAG_ENABLED_ACK : 0U) |
                     (SeClockProbe.ack_cleared ? KSHIM_SE_CLOCK_FLAG_ACK_CLEARED : 0U) |
                     (SeClockProbe.restored_ok ? KSHIM_SE_CLOCK_FLAG_RESTORED_OK : 0U) |
                     (SeClockProbe.vote_mismatch ? KSHIM_SE_CLOCK_FLAG_VOTE_MISMATCH : 0U) |
                     (SeClockProbe.bad_addr ? KSHIM_SE_CLOCK_FLAG_BAD_ADDR : 0U) |
                     (SeClockProbe.already_running ? KSHIM_SE_CLOCK_FLAG_ALREADY_RUN : 0U);
    record[at++] = cpu_to_fdt32(KSHIM_SE_CLOCK_EXPORT_VERSION);
    record[at++] = cpu_to_fdt32(flags);
    record[at++] = cpu_to_fdt32(SeClockProbe.bit);
    record[at++] = cpu_to_fdt32(SeClockProbe.polls);
    record[at++] = cpu_to_fdt32(clk_hi32(SeClockProbe.vote_addr));
    record[at++] = cpu_to_fdt32(clk_lo32(SeClockProbe.vote_addr));
    record[at++] = cpu_to_fdt32(SeClockProbe.vote_before);
    record[at++] = cpu_to_fdt32(SeClockProbe.vote_asked);
    record[at++] = cpu_to_fdt32(SeClockProbe.vote_after);
    record[at++] = cpu_to_fdt32(clk_hi32(SeClockProbe.halt_addr));
    record[at++] = cpu_to_fdt32(clk_lo32(SeClockProbe.halt_addr));
    record[at++] = cpu_to_fdt32(SeClockProbe.halt_at_enable);
    record[at++] = cpu_to_fdt32(SeClockProbe.halt_seen);
    record[at++] = cpu_to_fdt32(SeClockProbe.halt_after_restore);
    record[at++] = cpu_to_fdt32(SeClockProbe.rcg_before);
    record[at++] = cpu_to_fdt32(SeClockProbe.rcg_after);
    record[at++] = cpu_to_fdt32(SeClockProbe.status_bit);
    record[at++] = cpu_to_fdt32(SeClockProbe.polls_at_ack);
    record[at++] = cpu_to_fdt32(SeClockProbe.polls_at_release);
    record[at++] = cpu_to_fdt32(SeClockProbe.rcg_at_ack);
    if (at != KSHIM_SE_CLOCK_CELLS) return -EINVAL;
    char name[24];
    snprintf(name, sizeof(name), "kshim,se-clk-v%u", KSHIM_SE_CLOCK_EXPORT_VERSION);
    return fdt_setprop(fdt, chosen, name, record, sizeof(record));
}
