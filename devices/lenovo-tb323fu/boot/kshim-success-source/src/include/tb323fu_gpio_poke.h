/* SPDX-License-Identifier: MIT */
/*
 * Layer 7: touch the panel's own control lines -- and leave them exactly where
 * this boot found them.
 *
 * The round that reads the touch controller has to hold its reset line the way
 * the vendor driver does: released, asserted low for ~10 ms, released again,
 * and only then talk on the bus. 层5 read both lines on hardware (reset
 * gpio66 CTL 0x00000001 / IO 0, interrupt gpio158 CTL 0x00000001 / IO 1), so
 * at launcher time the reset pad is an **input**: CTL bit 9 (oe_bit in
 * PINGROUP()) is clear and the panel is being held by its external circuit, not
 * by us. 层6a proved this launcher can write a TLMM CTL cell and put the exact
 * value back. What has never been tested is whether the pad actually follows.
 *
 * Upstream pinctrl-msm drives a pin in two steps and on this SoC the two steps
 * are in two different registers (see the field table in kaanapali_hw.h):
 *   msm_gpio_direction_output(): IO bit 1 (out_bit) = value, then CTL bit 9
 *   (oe_bit) set;  tlmm_gpio_get(): CTL bit 9 set -> read IO bit 1, clear ->
 *   read IO bit 0 (in_bit, the live pad level).
 * So a pulse that only writes the IO cell would sit in a latch and never reach
 * the reset line -- the round would measure nothing and report success. This
 * round therefore writes both, in upstream's order, and puts **both** back.
 *
 * The IO cell's bit 0 is not ours: it is the pad's own level. It is published
 * raw at every step, which is what makes "the pad really moved" a measurement
 * instead of a promise -- and it is why the restore check compares the latch
 * bit, not the whole word.
 *
 * The interrupt line is an observer: its IO cell (bit 0 = pad level) is sampled
 * four times around the pulse, once of them 50 ms after the release edge, which
 * is the sample that would catch a controller announcing itself after coming out
 * of reset. Its CTL cell is only ever read.
 *
 * 层7b adds one more question, still without a single write to the interrupt
 * side: does TLMM latch an edge in its INTR_STAT raw bit while the interrupt
 * is not enabled at all? That decides whether the controller round can pick up
 * an interrupt by *reading a register* instead of sampling the pad fast. The
 * round reads both pins' INTR_CFG (before/after, must be bit-identical) and
 * INTR_STAT (before, at the release edge, after the window, after the hand-back).
 * Reading only gpio158 would leave "nothing moved" ambiguous between "the panel
 * never spoke" and "the latch does not work un-enabled", so the pulse pin gpio66 --
 * whose edge 层7 proved we created on the pad -- is read the same way as a
 * control. On top, the interrupt pad is sampled in a short burst so a brief pulse
 * between two single samples has a chance of being seen directly.
 *
 * Everything is refusal-first: no measurement from this boot, a CTL that no
 * longer matches this boot's snapshot, or a mux that is not plain GPIO on either
 * pin means not a single write happens.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <touch_nvt.h>

/* The reset pulse lengths. Kept explicit so the decoder can say how long the
 * line was really held, and so a host test can check the pulse was bounded. */
#define KSHIM_GPIO_RESET_LOW_MS   10U   /* vendor-class reset width */
#define KSHIM_GPIO_RESET_SETTLE_MS 1U   /* margin on each edge      */
#define KSHIM_GPIO_INT_LATE_MS     50U  /* wait for a post-reset interrupt */
#define KSHIM_GPIO_INT_BURST_SAMPLES 16U /* then look at the line a few times */
#define KSHIM_GPIO_INT_BURST_GAP_MS   2U

typedef struct {
    bool attempted;
    bool refused;              /* a preflight failed: nothing was written      */
    bool oe_was_out;           /* this boot found the pad already driving      */
    bool oe_set_ok;            /* CTL read back with bit 9 set while driving   */
    bool latch_high_ok;        /* IO bit 1 set after the "released" write      */
    bool latch_low_ok;         /* IO bit 1 clear after the "asserted" write    */
    bool latch_release_ok;
    bool pad_high_ok;          /* IO bit 0 read high while we drove high       */
    bool pad_low_ok;           /* IO bit 0 read low while we drove low         */
    bool pad_release_ok;       /* IO bit 0 read high again after the release   */
    bool latch_restored_ok;    /* IO bit 1 back to this boot's value           */
    bool ctl_restored_ok;      /* CTL word back to this boot's value           */
    bool int_ctl_stable;       /* the interrupt pin's CTL is still this boot's */
    bool int_went_low;         /* interrupt pad level seen low in any sample   */
    bool int_went_high;

    uint32_t reset_pin, int_pin;
    uint64_t reset_ctl_addr, int_ctl_addr;
    uint32_t ctl_before, ctl_driving, ctl_restored;
    uint32_t io_before, asked_high, rb_high, asked_low, rb_low;
    uint32_t asked_release, rb_release, io_restored;
    uint32_t int_io_at_high, int_io_at_low, int_io_at_release;
    uint32_t int_io_late, int_io_after_restore;
    uint32_t int_ctl_after;

    /* 层7b: the interrupt latch cells of both pins. Read only, never written. */
    uint64_t int_intr_cfg_addr, int_intr_stat_addr;
    uint32_t int_cfg_before, int_cfg_after;
    uint32_t int_stat_before, int_stat_at_release, int_stat_after_window,
             int_stat_after_restore;
    uint32_t rst_cfg_before, rst_cfg_after;
    uint32_t rst_stat_before, rst_stat_after_window;
    uint32_t burst_samples, burst_low, burst_high, burst_transitions;
    bool int_stat_changed, int_raw_before, int_raw_after;
    bool rst_stat_changed, rst_raw_before, rst_raw_after;
    bool int_cfg_untouched, rst_cfg_untouched, burst_edge;
} kshim_gpio_poke_t;

typedef uint32_t (*kshim_gpio_reader)(uint64_t address, void *context);
typedef void (*kshim_gpio_writer)(uint64_t address, uint32_t value, void *context);
/* A delay in milliseconds, injected so a host test does not sleep and can check
 * that the pulse really was bounded. */
typedef void (*kshim_gpio_delay)(void *context, uint32_t milliseconds);

/* basis is this boot's read-only snapshot; without it nothing is written. */
int kshim_gpio_poke(kshim_gpio_reader read, kshim_gpio_writer write,
                    kshim_gpio_delay delay, void *context,
                    const struct kshim_nvt_mmio *basis, kshim_gpio_poke_t *out);

void kshim_gpio_poke_record(const kshim_gpio_poke_t *probe);
int kshim_gpio_poke_snapshot(kshim_gpio_poke_t *probe);
void kshim_gpio_poke_report(const kshim_gpio_poke_t *probe);
/* Publishes /chosen:kshim,gpio-poke-v<version> (v1 25 cells, v2 appends 18). */
int kshim_gpio_poke_export(void *fdt);

#define KSHIM_GPIO_FLAG_ATTEMPTED       (1U << 0)
#define KSHIM_GPIO_FLAG_REFUSED         (1U << 1)
#define KSHIM_GPIO_FLAG_OE_WAS_OUT      (1U << 2)
#define KSHIM_GPIO_FLAG_OE_SET          (1U << 3)
#define KSHIM_GPIO_FLAG_LATCH_HIGH      (1U << 4)
#define KSHIM_GPIO_FLAG_LATCH_LOW       (1U << 5)
#define KSHIM_GPIO_FLAG_LATCH_RELEASE   (1U << 6)
#define KSHIM_GPIO_FLAG_PAD_HIGH        (1U << 7)
#define KSHIM_GPIO_FLAG_PAD_LOW         (1U << 8)
#define KSHIM_GPIO_FLAG_PAD_RELEASE     (1U << 9)
#define KSHIM_GPIO_FLAG_LATCH_RESTORED  (1U << 10)
#define KSHIM_GPIO_FLAG_CTL_RESTORED    (1U << 11)
#define KSHIM_GPIO_FLAG_INT_CTL_STABLE  (1U << 12)
#define KSHIM_GPIO_FLAG_INT_LOW         (1U << 13)
#define KSHIM_GPIO_FLAG_INT_HIGH        (1U << 14)

#define KSHIM_GPIO_FLAG_INT_STAT_CHANGED  (1U << 15)
#define KSHIM_GPIO_FLAG_INT_RAW_BEFORE    (1U << 16)
#define KSHIM_GPIO_FLAG_INT_RAW_AFTER     (1U << 17)
#define KSHIM_GPIO_FLAG_RST_STAT_CHANGED  (1U << 18)
#define KSHIM_GPIO_FLAG_RST_RAW_BEFORE    (1U << 19)
#define KSHIM_GPIO_FLAG_RST_RAW_AFTER     (1U << 20)
#define KSHIM_GPIO_FLAG_INT_CFG_UNTOUCHED (1U << 21)
#define KSHIM_GPIO_FLAG_RST_CFG_UNTOUCHED (1U << 22)
#define KSHIM_GPIO_FLAG_BURST_EDGE        (1U << 23)

#define KSHIM_GPIO_POKE_EXPORT_VERSION 2U
