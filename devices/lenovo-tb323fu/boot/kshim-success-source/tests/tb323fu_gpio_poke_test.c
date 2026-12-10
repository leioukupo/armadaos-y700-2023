/* SPDX-License-Identifier: MIT */
/*
 * A reset pulse on a real panel is the first time this launcher moves a pin
 * that something external is watching. So these tests check four separate
 * promises, and the fake they run against models the registers the way
 * pinctrl-kaanapali.c describes them rather than the way this round hoped:
 *
 *   CTL bit 9   output enable -- the pad only actually drives the line while
 *               this is set, so a round that never touches CTL measures
 *               nothing (that is the mistake this file exists to prevent);
 *   IO  bit 1   the driven value latch -- the only bit of the IO cell that is
 *               ours, and the only one a "put it back" check may compare;
 *   IO  bit 0   the pad's own level -- written by the board, not by us, and
 *               therefore both the best evidence that the pulse left the chip
 *               and something a restore check must never insist on;
 *   INTR_CFG / INTR_STAT at CTL+8 / CTL+0xC -- 层7b's observer: reads only, and
 *               whether the raw latch (bit 4) fires at all while the interrupt
 *               is not enabled is exactly what the round goes to find out.
 *
 * The starting values are the ones 层1c read on hardware: reset CTL 0x00000001
 * (mux 0 = GPIO, pull field 1, OE clear -> an input) with IO 0, interrupt CTL
 * 0x00000001 with IO 1.
 */
#include <kaanapali_hw.h>
#include <libfdt.h>
#include <tb323fu_gpio_poke.h>
#include <touch_nvt.h>

#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define RESET_CTL   kshim_g5_tlmm_ctl(KSHIM_G5_TOUCH_PIN_RESET)
#define RESET_IO    (RESET_CTL + KSHIM_G5_TLMM_IO_OFF)
#define RESET_ICFG  (RESET_CTL + KSHIM_G5_TLMM_INTR_CFG_OFF)
#define RESET_ISTAT (RESET_CTL + KSHIM_G5_TLMM_INTR_STAT_OFF)
#define INT_CTL     kshim_g5_tlmm_ctl(KSHIM_G5_TOUCH_PIN_INT)
#define INT_IO      (INT_CTL + KSHIM_G5_TLMM_IO_OFF)
#define INT_ICFG    (INT_CTL + KSHIM_G5_TLMM_INTR_CFG_OFF)
#define INT_ISTAT   (INT_CTL + KSHIM_G5_TLMM_INTR_STAT_OFF)

#define HW_RESET_CTL 0x00000001U   /* 层1c on the board: mux GPIO, OE clear */
#define HW_RESET_IO  0x00000000U   /* 层1c on the board: the pad sits low    */
#define HW_INT_CTL   0x00000001U   /* 层1c: mux GPIO, an input               */
#define HW_INT_IO    0x00000001U   /* 层1c: the line idles high              */
#define HW_ICFG      0x00000000U   /* nothing enabled: no interrupt owner     */

static uint32_t FakeCtlReset, FakeLatchReset, FakeCtlInt;
static uint32_t FakePadWhenInput;      /* what the board holds the reset line at */
static unsigned PadIgnoresDriver;      /* 1 = the board out-drives our pad        */
static uint32_t WritesIo, WritesCtl, IllegalWrites;
static uint32_t IntSingles[3];         /* the three one-shot interrupt samples   */
static uint32_t IntAfterRestore;
static unsigned IntBurstToggles;       /* 1 = a short pulse inside the burst     */
static unsigned IntStep;               /* how many interrupt pad reads so far    */
static unsigned DelayTotalMs;
/* The two independent latches 层7b has to be able to tell apart. */
static unsigned IntLatchWorks, IntSpoke;   /* observer: does it latch / did it move */
static unsigned RstLatchWorks;             /* control: our own edge visible?        */

/* The reset IO cell as hardware answers it: the latch is what we last wrote,
 * the level bit is driven by our pad while OE is set and by the board when it
 * is not. */
static uint32_t modeled_reset_io(void)
{
    uint32_t latch = FakeLatchReset & KSHIM_G5_TLMM_IO_OUT;
    uint32_t level;
    if (PadIgnoresDriver || !(FakeCtlReset & KSHIM_G5_TLMM_CTL_OE))
        level = FakePadWhenInput ? 1U : 0U;
    else
        level = latch ? 1U : 0U;
    return latch | level;
}

/* Has the release edge happened yet? The third write to the latch cell is the
 * release, and 层7b reads the latch cells right after it. */
static unsigned released(void) { return WritesIo >= 3U; }

static uint32_t modeled_istat(unsigned works, unsigned edge)
{
    if (works && released() && edge) return KSHIM_G5_TLMM_ISTAT_RAW;
    return 0U;
}

static uint32_t fake_read(uint64_t address, void *context)
{
    (void)context;
    if (address == RESET_CTL) return FakeCtlReset;
    if (address == RESET_IO) return modeled_reset_io();
    if (address == RESET_ICFG) return HW_ICFG;
    if (address == RESET_ISTAT) return modeled_istat(RstLatchWorks, 1U);
    if (address == INT_CTL) return FakeCtlInt;
    if (address == INT_ICFG) return HW_ICFG;
    if (address == INT_ISTAT) return modeled_istat(IntLatchWorks, IntSpoke);
    if (address == INT_IO) {
        uint32_t value;
        if (IntStep < 3U) value = IntSingles[IntStep];
        else if (IntStep < 3U + KSHIM_GPIO_INT_BURST_SAMPLES) {
            unsigned at = IntStep - 3U;
            value = (IntBurstToggles && ((at / 2U) & 1U)) ? 0U : HW_INT_IO;
        } else value = IntAfterRestore;
        ++IntStep;
        return value;
    }
    return 0U;
}

static void fake_write(uint64_t address, uint32_t value, void *context)
{
    (void)context;
    if (address == RESET_IO) { ++WritesIo; FakeLatchReset = value; return; }
    if (address == RESET_CTL) { ++WritesCtl; FakeCtlReset = value; return; }
    ++IllegalWrites;   /* the interrupt pin's cells, the latch cells, anything */
}

static void fake_delay(void *context, uint32_t milliseconds)
{
    (void)context;
    DelayTotalMs += milliseconds;
}

static void fake_reset(void)
{
    FakeCtlReset = HW_RESET_CTL; FakeLatchReset = HW_RESET_IO;
    FakeCtlInt = HW_INT_CTL; FakePadWhenInput = 0U;
    WritesIo = WritesCtl = IllegalWrites = 0U;
    PadIgnoresDriver = 0U;
    IntStep = 0U; DelayTotalMs = 0U;
    IntSingles[0] = HW_INT_IO; IntSingles[1] = HW_INT_IO; IntSingles[2] = HW_INT_IO;
    IntAfterRestore = HW_INT_IO;
    IntBurstToggles = 0U;
    IntLatchWorks = 0U; IntSpoke = 0U; RstLatchWorks = 0U;
}

static void basis_of(struct kshim_nvt_mmio *basis)
{
    memset(basis, 0, sizeof(*basis));
    basis->collected = true;
    basis->read_mask = (1U << KSHIM_NVT_PIN_SLOT_RESET) | (1U << KSHIM_NVT_PIN_SLOT_INT);
    basis->pin[KSHIM_NVT_PIN_SLOT_RESET] = KSHIM_G5_TOUCH_PIN_RESET;
    basis->pin[KSHIM_NVT_PIN_SLOT_INT] = KSHIM_G5_TOUCH_PIN_INT;
    basis->ctl_addr[KSHIM_NVT_PIN_SLOT_RESET] = RESET_CTL;
    basis->ctl_addr[KSHIM_NVT_PIN_SLOT_INT] = INT_CTL;
    basis->ctl[KSHIM_NVT_PIN_SLOT_RESET] = HW_RESET_CTL;
    basis->ctl[KSHIM_NVT_PIN_SLOT_INT] = HW_INT_CTL;
    basis->io[KSHIM_NVT_PIN_SLOT_RESET] = HW_RESET_IO;
    basis->io[KSHIM_NVT_PIN_SLOT_INT] = HW_INT_IO;
}

static void run(kshim_gpio_poke_t *p)
{
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, p) == 0);
}

static void test_pulse_enables_the_driver_and_hands_both_cells_back(void)
{
    fake_reset();
    kshim_gpio_poke_t p;
    run(&p);
    assert(p.attempted && !p.refused);
    assert(p.reset_pin == KSHIM_G5_TOUCH_PIN_RESET && p.int_pin == KSHIM_G5_TOUCH_PIN_INT);
    assert(p.reset_ctl_addr == RESET_CTL && p.int_ctl_addr == INT_CTL);
    assert(!p.oe_was_out);                    /* 层1c: the pad was an input */
    assert(p.ctl_before == HW_RESET_CTL && p.io_before == HW_RESET_IO);
    /* Latch first, then OE -- and the pad's own level bit follows the latch,
     * which is the only evidence that the pulse left the chip. */
    assert(p.asked_high == 0x2U && p.ctl_driving == (HW_RESET_CTL | KSHIM_G5_TLMM_CTL_OE));
    assert(p.oe_set_ok);
    assert(p.rb_high == 0x3U && p.latch_high_ok && p.pad_high_ok);
    assert(p.asked_low == 0x0U && p.rb_low == 0x0U && p.latch_low_ok && p.pad_low_ok);
    assert(p.asked_release == 0x2U && p.rb_release == 0x3U && p.latch_release_ok &&
           p.pad_release_ok);
    /* Both cells back: CTL exactly as found, and the latch bit back even though
     * the board may have moved the level bit underneath us. */
    assert(p.ctl_restored == HW_RESET_CTL && p.ctl_restored_ok);
    assert((p.io_restored & KSHIM_G5_TLMM_IO_OUT) == 0U && p.latch_restored_ok);
    assert(p.int_ctl_after == HW_INT_CTL && p.int_ctl_stable);
    /* 层7b: the interrupt cells were only ever read, and with nothing latching
     * in this default they report a quiet line. */
    assert(p.int_intr_cfg_addr == INT_ICFG && p.int_intr_stat_addr == INT_ISTAT);
    assert(p.int_cfg_before == HW_ICFG && p.int_cfg_after == HW_ICFG && p.int_cfg_untouched);
    assert(p.rst_cfg_before == HW_ICFG && p.rst_cfg_after == HW_ICFG && p.rst_cfg_untouched);
    assert(p.int_stat_before == 0U && p.int_stat_at_release == 0U &&
           p.int_stat_after_window == 0U && p.int_stat_after_restore == 0U);
    assert(!p.int_stat_changed && !p.int_raw_before && !p.int_raw_after);
    assert(p.rst_stat_before == 0U && p.rst_stat_after_window == 0U && !p.rst_stat_changed);
    assert(p.burst_samples == KSHIM_GPIO_INT_BURST_SAMPLES);
    assert(p.burst_high == KSHIM_GPIO_INT_BURST_SAMPLES && p.burst_low == 0U &&
           p.burst_transitions == 0U && !p.burst_edge);
    /* Four writes to the latch cell, two to the direction cell, nothing
     * anywhere else, and the whole sequence is as long as it says it is. */
    assert(WritesIo == 4U && WritesCtl == 2U && IllegalWrites == 0U);
    assert(FakeCtlReset == HW_RESET_CTL && modeled_reset_io() == FakePadWhenInput);
    assert(DelayTotalMs == KSHIM_GPIO_RESET_SETTLE_MS + KSHIM_GPIO_RESET_LOW_MS +
                          KSHIM_GPIO_INT_LATE_MS +
                          KSHIM_GPIO_INT_BURST_SAMPLES * KSHIM_GPIO_INT_BURST_GAP_MS);
}

/* The pair this round exists to separate: the control pin (our own edge on
 * gpio66, which 层7 proved reaches the pad) shows whether an un-enabled TLMM
 * latch can be seen at all; the observer pin shows whether the panel spoke. */
static void test_control_latches_but_observer_quiet(void)
{
    fake_reset();
    RstLatchWorks = 1U; IntLatchWorks = 1U; IntSpoke = 0U;
    kshim_gpio_poke_t p;
    run(&p);
    assert(p.attempted);
    assert(p.rst_stat_changed && !p.rst_raw_before && p.rst_raw_after);
    assert(!p.int_stat_changed && !p.int_raw_after);
    assert(p.int_cfg_untouched && p.rst_cfg_untouched && IllegalWrites == 0U);
}

static void test_observer_latches_too(void)
{
    fake_reset();
    RstLatchWorks = 1U; IntLatchWorks = 1U; IntSpoke = 1U;
    kshim_gpio_poke_t p;
    run(&p);
    assert(p.rst_stat_changed && p.rst_raw_after);
    assert(p.int_stat_changed && !p.int_raw_before && p.int_raw_after);
    assert(p.int_stat_at_release == KSHIM_G5_TLMM_ISTAT_RAW ||
           p.int_stat_after_window == KSHIM_G5_TLMM_ISTAT_RAW);
    assert(p.int_cfg_before == p.int_cfg_after && IllegalWrites == 0U);
}

/* Neither latch answers: the round must still hand everything back, and the
 * decoder gets to say "看不见，不能下结论" rather than a fake negative. */
static void test_no_latch_visible_still_restores(void)
{
    fake_reset();
    RstLatchWorks = 0U; IntLatchWorks = 0U; IntSpoke = 1U;
    kshim_gpio_poke_t p;
    run(&p);
    assert(p.attempted && !p.rst_stat_changed && !p.int_stat_changed);
    assert(p.ctl_restored_ok && p.latch_restored_ok && p.int_cfg_untouched);
    assert(WritesIo == 4U && WritesCtl == 2U && IllegalWrites == 0U);
}

/* A short pulse between two single samples: the burst is what catches it. */
static void test_burst_catches_a_short_pulse(void)
{
    fake_reset();
    IntBurstToggles = 1U;
    kshim_gpio_poke_t p;
    run(&p);
    assert(p.burst_edge && p.burst_transitions > 0U);
    assert(p.burst_low > 0U && p.burst_high > 0U);
    assert(p.burst_low + p.burst_high == KSHIM_GPIO_INT_BURST_SAMPLES);
    /* The five one-shot samples stayed high: the burst summary is what caught
     * the pulse, which is exactly why the burst exists. */
    assert(p.int_went_high && !p.int_went_low);
}

/* The honest failure: every register answers us, the pad does not. */
static void test_pad_that_never_follows_is_reported_as_such(void)
{
    fake_reset();
    PadIgnoresDriver = 1U;                 /* the board out-drives our pad */
    FakePadWhenInput = 0U;                 /* and holds the line low       */
    kshim_gpio_poke_t p;
    run(&p);
    assert(p.attempted && !p.refused);
    assert(p.oe_set_ok);
    assert(p.latch_high_ok && p.latch_low_ok && p.latch_release_ok);
    assert(!p.pad_high_ok && p.pad_low_ok && !p.pad_release_ok);
    assert(p.latch_restored_ok && p.ctl_restored_ok);
    assert(WritesIo == 4U && WritesCtl == 2U && IllegalWrites == 0U);
}

static void test_mux_already_taken_is_refused(void)
{
    fake_reset();
    FakeCtlReset = HW_RESET_CTL | (KSHIM_G5_TOUCH_MUX_QUP4_SE0 << KSHIM_G5_TLMM_MUX_SHIFT);
    kshim_gpio_poke_t p;
    run(&p);
    assert(!p.attempted && p.refused);
    assert(WritesIo == 0U && WritesCtl == 0U && IllegalWrites == 0U);
}

/* The observer's mux matters too: on a pin owned by a function the IO level bit
 * is not a pad we can watch. */
static void test_interrupt_mux_taken_is_refused(void)
{
    fake_reset();
    FakeCtlInt = HW_INT_CTL | (KSHIM_G5_TOUCH_MUX_QUP4_SE0 << KSHIM_G5_TLMM_MUX_SHIFT);
    kshim_gpio_poke_t p;
    run(&p);
    assert(!p.attempted && p.refused);
    assert(WritesIo == 0U && WritesCtl == 0U && IllegalWrites == 0U && IntStep == 0U);
}

static void test_cell_that_moved_is_refused(void)
{
    fake_reset();
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    FakeCtlReset = HW_RESET_CTL | KSHIM_G5_TLMM_CTL_OE;   /* CTL drifted */
    kshim_gpio_poke_t p;
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, &p) == 0);
    assert(!p.attempted && p.refused && WritesIo == 0U && WritesCtl == 0U);
    fake_reset();
    basis_of(&basis);
    FakeLatchReset = KSHIM_G5_TLMM_IO_OUT;   /* somebody else has driven it */
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, &p) == 0);
    assert(!p.attempted && p.refused && WritesIo == 0U && WritesCtl == 0U);
    /* The pad's own level bit moving between the snapshot and the poke is not a
     * reason to refuse: it is not ours. */
    fake_reset();
    basis_of(&basis);
    FakePadWhenInput = 1U;
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, &p) == 0);
    assert(p.attempted && !p.refused && WritesCtl == 2U);
}

static void test_unread_int_slot_still_blocks_the_pulse(void)
{
    /* The pulse is only worth reading next to a line we actually measured. */
    fake_reset();
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    basis.read_mask &= ~(1U << KSHIM_NVT_PIN_SLOT_INT);
    kshim_gpio_poke_t p;
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, &p) == 0);
    assert(!p.attempted && p.refused && WritesIo == 0U && WritesCtl == 0U);
}

static void test_no_measurement_means_no_writes(void)
{
    fake_reset();
    kshim_gpio_poke_t p;
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, NULL, &p) == 0);
    assert(!p.attempted && p.refused);
    assert(WritesIo == 0U && WritesCtl == 0U && IllegalWrites == 0U);
    assert(kshim_gpio_poke(fake_read, fake_write, NULL, NULL, NULL, NULL) == -EINVAL);
}

static void test_export_round_trip(void)
{
    static uint8_t handoff[8192];
    fake_reset();
    RstLatchWorks = 1U; IntLatchWorks = 1U; IntSpoke = 1U; IntBurstToggles = 1U;
    kshim_gpio_poke_t p, again;
    assert(kshim_gpio_poke_snapshot(&again) == -ENODATA);
    assert(kshim_gpio_poke_export(handoff) == -ENODATA);

    run(&p);
    kshim_gpio_poke_record(&p);
    assert(kshim_gpio_poke_snapshot(&again) == 0);
    assert(again.burst_transitions > 0U);

    assert(fdt_create_empty_tree(handoff, 8192) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_gpio_poke_export(handoff) == 0);
    int chosen = fdt_path_offset(handoff, "/chosen");
    int length = 0;
    const fdt32_t *cells = fdt_getprop(handoff, chosen, "kshim,gpio-poke-v2", &length);
    assert(cells && length == 43 * 4);
    assert(fdt32_to_cpu(cells[0]) == KSHIM_GPIO_POKE_EXPORT_VERSION);
    assert(fdt32_to_cpu(cells[1]) & KSHIM_GPIO_FLAG_RST_STAT_CHANGED);
    assert(fdt32_to_cpu(cells[1]) & KSHIM_GPIO_FLAG_INT_STAT_CHANGED);
    assert(fdt32_to_cpu(cells[1]) & KSHIM_GPIO_FLAG_BURST_EDGE);
    assert(fdt32_to_cpu(cells[1]) & KSHIM_GPIO_FLAG_INT_CFG_UNTOUCHED);
    assert(fdt32_to_cpu(cells[1]) & KSHIM_GPIO_FLAG_RST_CFG_UNTOUCHED);
    /* v1's 25 cells keep their order and meaning. */
    assert(fdt32_to_cpu(cells[2]) == 66U);
    assert(fdt32_to_cpu(cells[4]) == 0x0F142000U);      /* reset CTL */
    assert(fdt32_to_cpu(cells[6]) == 0x00000201U);      /* driving (OE) */
    assert(fdt32_to_cpu(cells[10]) == 0x00000003U);     /* rb: pad high */
    assert(fdt32_to_cpu(cells[16]) == 158U);
    assert(fdt32_to_cpu(cells[18]) == 0x0F19E000U);     /* int CTL */
    /* 层7b's appended cells (v1's 25 keep their order): interrupt INTR_CFG,
     * INTR_STAT, the control pin's two cells, then the burst summary. */
    assert(fdt32_to_cpu(cells[25]) == 0U && fdt32_to_cpu(cells[26]) == 0x0F19E008U);
    assert(fdt32_to_cpu(cells[27]) == HW_ICFG && fdt32_to_cpu(cells[28]) == HW_ICFG);
    assert(fdt32_to_cpu(cells[29]) == 0U && fdt32_to_cpu(cells[30]) == 0x0F19E00CU);
    assert(fdt32_to_cpu(cells[31]) == 0U);                          /* before        */
    assert(fdt32_to_cpu(cells[32]) == KSHIM_G5_TLMM_ISTAT_RAW);     /* at release    */
    assert(fdt32_to_cpu(cells[33]) == KSHIM_G5_TLMM_ISTAT_RAW);     /* after window  */
    /* The raw latch is never acknowledged by this round, so it stays set after
     * the hand-back -- that is the point of a latch. */
    assert(fdt32_to_cpu(cells[34]) == KSHIM_G5_TLMM_ISTAT_RAW);     /* after restore */
    assert(fdt32_to_cpu(cells[35]) == HW_ICFG && fdt32_to_cpu(cells[36]) == HW_ICFG);
    assert(fdt32_to_cpu(cells[37]) == 0U);                          /* rst before    */
    assert(fdt32_to_cpu(cells[38]) == KSHIM_G5_TLMM_ISTAT_RAW);     /* rst after     */
    assert(fdt32_to_cpu(cells[39]) == KSHIM_GPIO_INT_BURST_SAMPLES);
    assert(fdt32_to_cpu(cells[40]) + fdt32_to_cpu(cells[41]) == KSHIM_GPIO_INT_BURST_SAMPLES);
    assert(fdt32_to_cpu(cells[40]) > 0U && fdt32_to_cpu(cells[41]) > 0U);
    assert(fdt32_to_cpu(cells[42]) > 0U);                           /* transitions   */
    kshim_gpio_poke_report(&p);
}

int main(void)
{
    /* The recorder is process-static, so the "nothing recorded yet" assertions
     * have to run before anything is poked. */
    test_export_round_trip();
    test_pulse_enables_the_driver_and_hands_both_cells_back();
    test_control_latches_but_observer_quiet();
    test_observer_latches_too();
    test_no_latch_visible_still_restores();
    test_burst_catches_a_short_pulse();
    test_pad_that_never_follows_is_reported_as_such();
    test_mux_already_taken_is_refused();
    test_interrupt_mux_taken_is_refused();
    test_cell_that_moved_is_refused();
    test_unread_int_slot_still_blocks_the_pulse();
    test_no_measurement_means_no_writes();
    printf("tb323fu_gpio_poke_test: PASS\n");
    return 0;
}
