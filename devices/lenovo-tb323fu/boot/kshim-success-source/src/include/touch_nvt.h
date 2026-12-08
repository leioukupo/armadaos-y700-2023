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
