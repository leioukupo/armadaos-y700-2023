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
 *               and something a restore check must never insist on.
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

#define RESET_CTL  kshim_g5_tlmm_ctl(KSHIM_G5_TOUCH_PIN_RESET)
#define RESET_IO   (RESET_CTL + KSHIM_G5_TLMM_IO_OFF)
#define INT_CTL    kshim_g5_tlmm_ctl(KSHIM_G5_TOUCH_PIN_INT)
#define INT_IO     (INT_CTL + KSHIM_G5_TLMM_IO_OFF)

#define HW_RESET_CTL 0x00000001U   /* 层1c on the board: mux GPIO, OE clear */
#define HW_RESET_IO  0x00000000U   /* 层1c on the board: the pad sits low    */
#define HW_INT_CTL   0x00000001U   /* 层1c: mux GPIO, an input               */
#define HW_INT_IO    0x00000001U   /* 层1c: the line idles high              */

static uint32_t FakeCtlReset, FakeLatchReset, FakeCtlInt;
static uint32_t FakePadWhenInput;      /* what the board holds the reset line at */
static unsigned PadIgnoresDriver;      /* 1 = the board out-drives our pad        */
static uint32_t WritesIo, WritesCtl, IllegalWrites;
static uint32_t IntScript[5];          /* the int pad's level, in read order    */
static unsigned IntStep;
static unsigned DelayTotalMs;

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

static uint32_t fake_read(uint64_t address, void *context)
{
    (void)context;
    if (address == RESET_CTL) return FakeCtlReset;
    if (address == RESET_IO) return modeled_reset_io();
    if (address == INT_CTL) return FakeCtlInt;
    if (address == INT_IO) {
        uint32_t value = IntStep < 5 ? IntScript[IntStep] : HW_INT_IO;
        if (IntStep < 5) ++IntStep;
        return value;
    }
    return 0U;
}

static void fake_write(uint64_t address, uint32_t value, void *context)
{
    (void)context;
    if (address == RESET_IO) { ++WritesIo; FakeLatchReset = value; return; }
    if (address == RESET_CTL) { ++WritesCtl; FakeCtlReset = value; return; }
    ++IllegalWrites;             /* the interrupt cells, anything else */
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
    IntScript[0] = HW_INT_IO; IntScript[1] = HW_INT_IO; IntScript[2] = HW_INT_IO;
    IntScript[3] = 0U;        /* a wake-up edge inside the 50 ms window */
    IntScript[4] = HW_INT_IO;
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

static void test_pulse_enables_the_driver_and_hands_both_cells_back(void)
{
    fake_reset();
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_gpio_poke_t p;
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, &p) == 0);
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
     * the board has moved the level bit underneath us. */
    assert(p.ctl_restored == HW_RESET_CTL && p.ctl_restored_ok);
    assert((p.io_restored & KSHIM_G5_TLMM_IO_OUT) == 0U && p.latch_restored_ok);
    assert(p.int_ctl_after == HW_INT_CTL && p.int_ctl_stable);
    /* The line was watched at four moments, and it moved inside the late window:
     * one sample low, the others high. */
    assert(p.int_io_at_high == HW_INT_IO && p.int_io_at_low == HW_INT_IO);
    assert(p.int_io_at_release == HW_INT_IO && p.int_io_late == 0U);
    assert(p.int_went_high && p.int_went_low);
    /* Four writes to the latch cell, two to the direction cell, nothing
     * anywhere else, and the pulse was as long as the vendor driver asks for. */
    assert(WritesIo == 4U && WritesCtl == 2U && IllegalWrites == 0U);
    assert(FakeCtlReset == HW_RESET_CTL && modeled_reset_io() == FakePadWhenInput);
    assert(DelayTotalMs == KSHIM_GPIO_RESET_SETTLE_MS + KSHIM_GPIO_RESET_LOW_MS +
                          KSHIM_GPIO_INT_LATE_MS);
}

/* The honest failure: every register answers us, the pad does not. A board that
 * holds reset low harder than we drive it high has to show up as failed level
 * bits next to passing latch bits -- not as a round that claims success. */
static void test_pad_that_never_follows_is_reported_as_such(void)
{
    fake_reset();
    PadIgnoresDriver = 1U;                 /* the board out-drives our pad */
    FakePadWhenInput = 0U;                 /* and holds the line low       */
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_gpio_poke_t p;
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, &p) == 0);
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
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_gpio_poke_t p;
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, &p) == 0);
    assert(!p.attempted && p.refused);
    assert(WritesIo == 0U && WritesCtl == 0U && IllegalWrites == 0U);
}

/* The observer's mux matters too: on a pin owned by a function the IO level bit
 * is not a pad we can watch. */
static void test_interrupt_mux_taken_is_refused(void)
{
    fake_reset();
    FakeCtlInt = HW_INT_CTL | (KSHIM_G5_TOUCH_MUX_QUP4_SE0 << KSHIM_G5_TLMM_MUX_SHIFT);
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_gpio_poke_t p;
    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, &p) == 0);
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
    struct kshim_nvt_mmio basis;
    basis_of(&basis);
    kshim_gpio_poke_t p, again;
    assert(kshim_gpio_poke_snapshot(&again) == -ENODATA);
    assert(kshim_gpio_poke_export(handoff) == -ENODATA);

    assert(kshim_gpio_poke(fake_read, fake_write, fake_delay, NULL, &basis, &p) == 0);
    kshim_gpio_poke_record(&p);
    assert(kshim_gpio_poke_snapshot(&again) == 0);
    assert(again.int_io_late == 0U);

    assert(fdt_create_empty_tree(handoff, 8192) == 0);
    assert(fdt_add_subnode(handoff, 0, "chosen") >= 0);
    assert(kshim_gpio_poke_export(handoff) == 0);
    int chosen = fdt_path_offset(handoff, "/chosen");
    int length = 0;
    const fdt32_t *cells = fdt_getprop(handoff, chosen, "kshim,gpio-poke-v1", &length);
    assert(cells && length == 25 * 4);
    assert(fdt32_to_cpu(cells[0]) == KSHIM_GPIO_POKE_EXPORT_VERSION);
    assert(fdt32_to_cpu(cells[1]) == (KSHIM_GPIO_FLAG_ATTEMPTED | KSHIM_GPIO_FLAG_OE_SET |
                                      KSHIM_GPIO_FLAG_LATCH_HIGH | KSHIM_GPIO_FLAG_LATCH_LOW |
                                      KSHIM_GPIO_FLAG_LATCH_RELEASE | KSHIM_GPIO_FLAG_PAD_HIGH |
                                      KSHIM_GPIO_FLAG_PAD_LOW | KSHIM_GPIO_FLAG_PAD_RELEASE |
                                      KSHIM_GPIO_FLAG_LATCH_RESTORED |
                                      KSHIM_GPIO_FLAG_CTL_RESTORED |
                                      KSHIM_GPIO_FLAG_INT_CTL_STABLE |
                                      KSHIM_GPIO_FLAG_INT_LOW | KSHIM_GPIO_FLAG_INT_HIGH));
    assert(fdt32_to_cpu(cells[2]) == 66U);
    assert(fdt32_to_cpu(cells[4]) == 0x0F142000U);      /* reset CTL */
    assert(fdt32_to_cpu(cells[5]) == HW_RESET_CTL);     /* found       */
    assert(fdt32_to_cpu(cells[6]) == 0x00000201U);      /* driving (OE) */
    assert(fdt32_to_cpu(cells[7]) == HW_RESET_CTL);     /* handed back  */
    assert(fdt32_to_cpu(cells[8]) == 0x00000000U);      /* io found     */
    assert(fdt32_to_cpu(cells[9]) == 0x00000002U);      /* latch high   */
    assert(fdt32_to_cpu(cells[10]) == 0x00000003U);     /* rb: pad high */
    assert(fdt32_to_cpu(cells[11]) == 0x00000000U);     /* latch low    */
    assert(fdt32_to_cpu(cells[12]) == 0x00000000U);     /* rb: pad low  */
    assert(fdt32_to_cpu(cells[14]) == 0x00000003U);     /* rb release   */
    assert(fdt32_to_cpu(cells[16]) == 158U);
    assert(fdt32_to_cpu(cells[18]) == 0x0F19E000U);     /* int CTL */
    assert(fdt32_to_cpu(cells[19]) == 0x00000001U);     /* int at high    */
    assert(fdt32_to_cpu(cells[20]) == 0x00000001U);     /* int at low     */
    assert(fdt32_to_cpu(cells[21]) == 0x00000001U);     /* int at release */
    assert(fdt32_to_cpu(cells[22]) == 0x00000000U);     /* int 50 ms late */
    assert(fdt32_to_cpu(cells[23]) == 0x00000001U);     /* int after restore */
    assert(fdt32_to_cpu(cells[24]) == HW_INT_CTL);      /* int CTL after     */
    kshim_gpio_poke_report(&p);
}

int main(void)
{
    /* The recorder is process-static, so the "nothing recorded yet" assertions
     * have to run before anything is poked. */
    test_export_round_trip();
    test_pulse_enables_the_driver_and_hands_both_cells_back();
    test_pad_that_never_follows_is_reported_as_such();
    test_mux_already_taken_is_refused();
    test_interrupt_mux_taken_is_refused();
    test_cell_that_moved_is_refused();
    test_unread_int_slot_still_blocks_the_pulse();
    test_no_measurement_means_no_writes();
    printf("tb323fu_gpio_poke_test: PASS\n");
    return 0;
}
