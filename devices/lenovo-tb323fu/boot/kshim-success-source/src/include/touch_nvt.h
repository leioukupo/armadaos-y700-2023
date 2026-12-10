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

struct kshim_nvt_board {
    int node;                            /* controller DT node, -1 if absent */
    int bus_node;                        /* parent SPI controller node */
    int clock_provider;                  /* GCC node the bus clocks come from */
    char bus_compatible[48];             /* first compatible of the bus node */
    uint64_t se_base, se_size;           /* GENI serial engine window */
    uint64_t gcc_base, gcc_size;         /* recorded only, never written in R1 */
    uint32_t chip_select;                /* child reg */
    uint32_t max_hz;                     /* spi-max-frequency */
    uint32_t int_pin, reset_pin;         /* TLMM numbers, KSHIM_NVT_NO_PIN if absent */
    uintptr_t int_addr, reset_addr;      /* resolved by the linear TLMM rule */
    unsigned pin_count;                  /* pins named by the child's pinctrl-0 */
    uint32_t pin[4];
    char pin_state[4][24];               /* state node name each pin came from */
    unsigned clock_count;
    uint32_t clock_id[4];
    char clock_name[4][16];
    bool pen_support;
};

/* Verified linear TLMM layouts: register = base + pin * 0x1000 + 4. kaanapali's
 * DT base already includes the bank shift the canoe driver adds, so it must not
 * be biased a second time. Pin 217 on canoe/kaanapali is the UFS reset output
 * and is excluded, as in src/dt/keys.c. */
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
    KSHIM_NVT_DT_FIELD_COUNT      /* == 29 cells == 116 bytes                  */
};

/* Called from the round-one probe with whatever the parser produced. */
void kshim_nvt_record(const struct kshim_nvt_board *board, int status);

/* Copies the last recording into *board; returns its status, or -ENODATA when
 * nothing was probed (so a decoder can tell "round absent" from "no chip"). */
int kshim_nvt_snapshot(struct kshim_nvt_board *board);

/* Writes /chosen:kshim,nvt-dt-v1 (KSHIM_NVT_DT_FIELD_COUNT u32 cells),
 * :kshim,nvt-dt-bus and :kshim,nvt-dt-pins (one cell per pinctrl state name,
 * NUL-separated names are not cells, so the state names stay out of the
 * record). The caller supplies the payload Linux DT with an existing /chosen
 * node and spare capacity; a libfdt error is diagnostic only and must never
 * stop the payload boot. Returns 0 or the first libfdt error. */
int kshim_nvt_export(void *fdt);
