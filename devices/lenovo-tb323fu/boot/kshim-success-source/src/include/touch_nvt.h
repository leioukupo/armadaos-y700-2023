/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What the runtime device tree says about the Novatek controller on this board.
 * This is deliberately descriptive, not actionable: R1 reports these facts and
 * writes nothing. In particular the GCC clock ids are recorded but never
 * resolved, because the SM8850P (kaanapali) GCC register map has not been
 * transcribed from vendor source yet, and an unverified clock write to a QUP
 * serial engine is a boot-hanging risk. */

#define KSHIM_NVT_NO_PIN 0xFFFFFFFFU
#define KSHIM_NVT_PIN_SLOTS 4
#define KSHIM_NVT_CLOCK_SLOTS 4

struct kshim_nvt_board {
    int node;                            /* controller DT node, -1 if absent */
    int bus_node;                        /* parent SPI controller node */
    int clock_provider;                  /* GCC node the bus clocks come from */
    char bus_compatible[48];             /* first compatible of the bus node */
    uint64_t se_base, se_size;           /* GENI serial engine window */
    uint64_t gcc_base, gcc_size;         /* recorded only, never written in R1 */
    uint32_t chip_select;                /* child reg */
    uint32_t max_hz;                     /* effective speed: child, else bus node */
    uint32_t max_hz_bus;                 /* speed declared on the SPI controller */
    uint32_t max_hz_child;               /* speed re-declared on the panel, 0 if not */
    uint32_t int_pin, reset_pin;         /* TLMM numbers, KSHIM_NVT_NO_PIN if absent */
    uint32_t int_flags, reset_flags;     /* raw gpio specifier flags, undecoded */
    uintptr_t int_addr, reset_addr;      /* resolved by the linear TLMM rule */
    uint64_t tlmm_base;                  /* provider reg those addresses came from */
    uint32_t tlmm_gpio_count;            /* pin count the layout table supplied */
    uint32_t ic_x_cfg_size, ic_y_cfg_size;   /* panel criteria subnode */
    uint32_t x_channels, y_channels;         /* panel criteria subnode */
    unsigned pin_count;                  /* distinct pins named by pinctrl-0 */
    uint32_t pin[KSHIM_NVT_PIN_SLOTS];
    char pin_state[KSHIM_NVT_PIN_SLOTS][24]; /* state node name each pin came from */
    unsigned clock_count;
    uint32_t clock_id[KSHIM_NVT_CLOCK_SLOTS];
    char clock_name[KSHIM_NVT_CLOCK_SLOTS][16];
    bool pen_support;
};

/* Verified linear TLMM layouts: register = base + pin * 0x1000 + 4.
 *
 * WARNING for this board: on TB323FU the firmware device tree declares the pin
 * controller as qcom,canoe-tlmm at 0xf000000 with a 0x202000 window, while the
 * upstream tree declares the same block (same GSI interrupt 208) as
 * qcom,kaanapali-tlmm at 0xf100000. The pin registers live in the latter bank,
 * so the address computed here from the *firmware* reg base is 1 MiB below the
 * real CTL/IO cell. It is published by round one as a DT fact -- "this is what
 * the firmware tree says" -- and it is NOT the address round two may write.
 * src/soc/kaanapali_hw.h carries the corrected map with its sources.
 * Pin 217 on canoe/kaanapali is the UFS reset output and is excluded, as in
 * src/dt/keys.c. */
uint32_t kshim_nvt_tlmm_gpio_count(const void *fdt, int provider);
int kshim_nvt_gpio_address(uintptr_t base, uint32_t pin, uint32_t gpio_count, uintptr_t *address);

/* Returns 0 when a usable, unambiguous "novatek,NVT-ts-spi" node was found. */
int kshim_dt_touch_nvt(const void *fdt, struct kshim_nvt_board *board);

/* One fact per printed line: the boot log ring truncates near 60 characters. */
void kshim_nvt_report(const struct kshim_nvt_board *board);

/* --- R1a-obs: publish the facts where they can actually be read back -------
 *
 * On TB323FU the runtime's printf goes to a PL011 UART that is not brought out,
 * pstore is empty (the live handoff tree carries no ramoops node) and the
 * launcher's reserved regions are no-map with CONFIG_STRICT_DEVMEM=y, so
 * /dev/mem reads fail with EFAULT. The one reader-verified channel is
 * /proc/device-tree/chosen/ -- which is exactly what kshim,boot-timing-ms,
 * kshim,mmu-early and kshim,edl-probe already use. So round one publishes the
 * same facts as a fixed big-endian u32 record in the payload Linux /chosen,
 * and the OS side decodes it. Nothing here touches MMIO.
 *
 * Index order is frozen for v1; append, never reorder. */
enum {
    KSHIM_NVT_DT_VERSION = 0,
    KSHIM_NVT_DT_STATUS,          /* 0 parsed, else negative errno as u32      */
    KSHIM_NVT_DT_SE_BASE_HI,
    KSHIM_NVT_DT_SE_BASE_LO,
    KSHIM_NVT_DT_SE_SIZE_HI,
    KSHIM_NVT_DT_SE_SIZE_LO,
    KSHIM_NVT_DT_GCC_BASE_HI,     /* recorded only: R1 never writes GCC        */
    KSHIM_NVT_DT_GCC_BASE_LO,
    KSHIM_NVT_DT_GCC_SIZE_HI,
    KSHIM_NVT_DT_GCC_SIZE_LO,
    KSHIM_NVT_DT_CHIP_SELECT,
    KSHIM_NVT_DT_MAX_HZ,
    KSHIM_NVT_DT_PEN_SUPPORT,
    KSHIM_NVT_DT_INT_PIN,         /* KSHIM_NVT_NO_PIN when the tree is silent  */
    KSHIM_NVT_DT_INT_ADDR_HI,     /* every 64-bit value is HI cell then LO cell */
    KSHIM_NVT_DT_INT_ADDR_LO,
    KSHIM_NVT_DT_RESET_PIN,
    KSHIM_NVT_DT_RESET_ADDR_HI,
    KSHIM_NVT_DT_RESET_ADDR_LO,
    KSHIM_NVT_DT_PIN_COUNT,
    KSHIM_NVT_DT_PIN0,            /* four fixed slots, unused ones zero        */
    KSHIM_NVT_DT_PIN1,
    KSHIM_NVT_DT_PIN2,
    KSHIM_NVT_DT_PIN3,
    KSHIM_NVT_DT_CLOCK_COUNT,
    KSHIM_NVT_DT_CLOCK0,          /* GCC clock ids, unresolved by design       */
    KSHIM_NVT_DT_CLOCK1,
    KSHIM_NVT_DT_CLOCK2,
    KSHIM_NVT_DT_CLOCK3,
    /* --- appended by R1a-fix (export version 2), never reordered ------------ */
    KSHIM_NVT_DT_INT_FLAGS,       /* 0x2001 here: polarity+pull, kept raw      */
    KSHIM_NVT_DT_RESET_FLAGS,
    KSHIM_NVT_DT_HZ_BUS,          /* what the tree declares on the serial eng. */
    KSHIM_NVT_DT_HZ_CHILD,        /* panel-level re-declaration, 0 if absent   */
    KSHIM_NVT_DT_TLMM_BASE_HI,    /* R1b needs the TLMM base the firmware tree */
    KSHIM_NVT_DT_TLMM_BASE_LO,    /* actually carries, not the Linux one       */
    KSHIM_NVT_DT_TLMM_GPIO_COUNT,
    KSHIM_NVT_DT_IC_X_CFG_SIZE,   /* panel geometry for the R2/R5 event decode */
    KSHIM_NVT_DT_IC_Y_CFG_SIZE,
    KSHIM_NVT_DT_X_CHANNELS,
    KSHIM_NVT_DT_Y_CHANNELS,
    KSHIM_NVT_DT_FIELD_COUNT      /* == 40 cells == 160 bytes                  */
};

#define KSHIM_NVT_DT_EXPORT_VERSION 2U

/* --- R1c: read-only hardware snapshot ---------------------------------
 * Round one proved what the firmware device tree *says*. The round that writes
 * TLMM and GCC cells needs one more fact first: that the addresses transcribed
 * in src/include/kaanapali_hw.h are cells this board answers on. Reading a
 * TLMM CTL/IO pair or a GCC branch register has no side effect, so this round
 * reads only -- no write, no barrier, no clock claim.
 *
 * collect() takes a reader instead of dereferencing itself so a host test can
 * assert *which addresses were asked for*. That is the regression that matters
 * here: on this board the pin bank is the firmware reg base plus 0x100000, and
 * a probe aimed one megabyte low still reads back plausible-looking zeros.
 */
enum {
    KSHIM_NVT_PIN_SLOT_RESET = 0,
    KSHIM_NVT_PIN_SLOT_INT,
    KSHIM_NVT_PIN_SLOT_MISO,
    KSHIM_NVT_PIN_SLOT_MOSI,
    KSHIM_NVT_PIN_SLOT_CLK,
    KSHIM_NVT_PIN_SLOT_CS,
    KSHIM_NVT_PIN_SLOT_COUNT
};

struct kshim_nvt_mmio {
    bool collected;
    uint32_t read_mask;                 /* bit i set when slot i was read      */
    uint32_t pin[KSHIM_NVT_PIN_SLOT_COUNT];
    uint64_t ctl_addr[KSHIM_NVT_PIN_SLOT_COUNT];   /* IO cell is ctl_addr + 4   */
    uint32_t ctl[KSHIM_NVT_PIN_SLOT_COUNT];
    uint32_t io[KSHIM_NVT_PIN_SLOT_COUNT];
    uint64_t gcc_vote_addr;  uint32_t gcc_vote;    /* shared wrap4 vote reg     */
    uint64_t gcc_halt_addr;  uint32_t gcc_halt;    /* this SE's branch status   */
    uint64_t gcc_rcg_addr;   uint32_t gcc_rcg;     /* this SE's clk_src rcgr    */
};

typedef uint32_t (*kshim_nvt_mmio_reader)(uint64_t address, void *context);

/* board may be NULL: the two control lines then come from the table instead of
 * the device tree. Returns 0, or -EINVAL on a bad argument. */
int kshim_nvt_mmio_collect(kshim_nvt_mmio_reader read, void *context,
                           const struct kshim_nvt_board *board,
                           struct kshim_nvt_mmio *out);
void kshim_nvt_mmio_record(const struct kshim_nvt_mmio *snapshot);
/* -ENODATA when no snapshot was taken, so a decoder can tell "round absent". */
int kshim_nvt_mmio_snapshot(struct kshim_nvt_mmio *out);
/* One fact per line, like the device-tree report; the console is silent on this
 * board, but the boot log ring still gets it. */
void kshim_nvt_mmio_report(const struct kshim_nvt_mmio *snapshot);

/* Publishes /chosen:kshim,nvt-mmio-v<version>. A libfdt error is diagnostic
 * only and must never stop the payload boot. */
int kshim_nvt_mmio_export(void *fdt);

#define KSHIM_NVT_MMIO_EXPORT_VERSION 1U

/* --- 层6b: the same cells read a second time --------------------------
 * A round that promises "then I put it back" should not grade its own
 * homework. The write rounds are followed by one more collection with the
 * same reader and the same cell list, published beside the original as
 * kshim,nvt-mmio-post-v1; the comparison is then two records taken at two
 * different moments, not one structure's bookkeeping about itself.
 */
void kshim_nvt_mmio_record_post(const struct kshim_nvt_mmio *snapshot);
/* -ENODATA when no post-read was taken, so the decoder can tell the
 * "predates 层6b" case from the "identical" case. */
int kshim_nvt_mmio_post_snapshot(struct kshim_nvt_mmio *out);
void kshim_nvt_mmio_report_post(const struct kshim_nvt_mmio *snapshot);
/* Same frozen layout as kshim_nvt_mmio_export(), different property name. */
int kshim_nvt_mmio_export_post(void *fdt);

/* Called from the round-one probe with whatever the parser produced. */
void kshim_nvt_record(const struct kshim_nvt_board *board, int status);

/* Copies the last recording into *board; returns its status, or -ENODATA when
 * nothing was probed (so a decoder can tell "round absent" from "no chip"). */
int kshim_nvt_snapshot(struct kshim_nvt_board *board);

/* Writes /chosen:kshim,nvt-dt-v<export version> (KSHIM_NVT_DT_FIELD_COUNT u32
 * cells), :kshim,nvt-dt-bus and one :kshim,nvt-dt-clock-<n> per recorded bus
 * clock ("<id>:<name>", enough to transcribe the GCC clock table). Pinctrl
 * state names stay out of the fixed record: the decoder needs the pin numbers.
 * The caller supplies the payload Linux DT with an existing /chosen
 * node and spare capacity; a libfdt error is diagnostic only and must never
 * stop the payload boot. Returns 0 or the first libfdt error. */
int kshim_nvt_export(void *fdt);
