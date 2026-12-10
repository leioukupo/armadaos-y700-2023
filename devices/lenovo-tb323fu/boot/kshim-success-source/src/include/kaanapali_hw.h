/* SPDX-License-Identifier: MIT */
/*
 * SM8850P / Kaanapali (TB323FU, board "baldur") hardware facts for the touch
 * path. Every number here names the source it came from; nothing is inferred
 * from the other generation. Read this file before writing any MMIO.
 *
 * Sources, all fetched and read on 2026-12-10:
 *   upstream v7.3-rc4 drivers/pinctrl/qcom/pinctrl-kaanapali.c  (sha256 in
 *     devices/lenovo-tb323fu/docs/touch-menu-port-rounds.md)
 *   upstream v7.3-rc4 drivers/clk/qcom/gcc-kaanapali.c
 *   upstream v7.3-rc4 include/dt-bindings/clock/qcom,kaanapali-gcc.h
 *   upstream v7.3-rc4 arch/arm64/boot/dts/qcom/kaanapali.dtsi
 *   the firmware tree this board actually boots: /sys/firmware/fdt read off
 *     the running Android side (android-live-fdt.dtb) and the dtbo carved out
 *     of the EDL read-back
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* --- TLMM: the 1 MiB trap -------------------------------------------------
 * The same pin controller appears under two different bases:
 *   firmware/ABL tree : qcom,canoe-tlmm    reg = 0xf000000 + 0x202000
 *   upstream tree     : qcom,kaanapali-tlmm reg = 0xf100000 + 0x300000
 * both with GSI interrupt 208, so it is one block. The pin registers sit in the
 * bank upstream points at, i.e. firmware base + 0x100000. That is the same
 * shift the canoe driver adds on SM8475, and it is why the address published
 * by the round-one probe (derived from the firmware reg) is NOT a hardware
 * register address: it is exactly 1 MiB below every pin.
 */
#define KSHIM_G5_TLMM_FIRMWARE_BASE 0xF000000U
#define KSHIM_G5_TLMM_BANK_SHIFT    0x100000U
#define KSHIM_G5_TLMM_PIN_BANK      (KSHIM_G5_TLMM_FIRMWARE_BASE + KSHIM_G5_TLMM_BANK_SHIFT)
#define KSHIM_G5_TLMM_STRIDE        0x1000U   /* REG_SIZE in pinctrl-kaanapali.c */
#define KSHIM_G5_TLMM_CTL_OFF       0x0U      /* mux, pull, drive strength, OE  */
#define KSHIM_G5_TLMM_IO_OFF        0x4U      /* in / out / status              */
#define KSHIM_G5_TLMM_INTR_CFG_OFF  0x8U
#define KSHIM_G5_TLMM_INTR_STAT_OFF 0xCU
/* INTR_CFG / INTR_STAT fields (same PINGROUP()): intr_enable_bit = 0,
 * intr_polarity_bit = 1, intr_detection bits 2..3, intr_target_bit = 8 in
 * INTR_CFG; intr_status_bit = 0 and intr_raw_status_bit = 4 in INTR_STAT.
 * The raw bit is the interesting one: it is TLMM's own latch of an edge.
 * Whether it latches while the interrupt is NOT enabled is a hardware answer
 * this board has not been asked yet -- 层7b asks it with a control pin whose
 * edge we know we created ourselves. */
#define KSHIM_G5_TLMM_ISTAT_STATUS  (1U << 0)
#define KSHIM_G5_TLMM_ISTAT_RAW     (1U << 4)
#define KSHIM_G5_TLMM_ICFG_ENABLE   (1U << 0)
#define KSHIM_G5_TLMM_PIN_MAX       218U      /* gpio-ranges = <&tlmm 0 0 0xda> */

/* Bit fields from PINGROUP() in pinctrl-kaanapali.c. They are bit
 * *positions*, and they belong to two different registers -- PINGROUP() names
 * in_bit / out_bit next to io_reg, and oe_bit next to ctl_reg:
 *   CTL (pin base + 0)   pull CTL[1:0], mux CTL[5:2], drive CTL[8:6],
 *                        output enable CTL bit 9, egpio present/enable 11/12
 *   IO  (pin base + 4)   bit 0 = the live pad level (what tlmm_gpio_get reads
 *                        while the pad is an input), bit 1 = the driven value
 *                        latch (what msm_gpio_direction_output writes first).
 * 层7 nearly shipped "IO bit 1 = output enable, bit 0 = value" -- that is the
 * older pinctrl-msm layout, not this SoC's. On kaanapali the output enable is
 * CTL bit 9, so a round that only writes the IO cell never reaches the pad.
 * Upstream's order is: write the IO latch, then set CTL bit 9.
 */
#define KSHIM_G5_TLMM_PULL_BIT      0U        /* CTL: pull field, 2 bits  */
#define KSHIM_G5_TLMM_IN_BIT        0U        /* IO : live pad level      */
#define KSHIM_G5_TLMM_OUT_BIT       1U        /* IO : driven value latch  */
/* Function select. PINGROUP() lists 12 functions with mux_bit = 2, and
 * pinctrl-msm derives the field width from the function count: fls(12 - 1) = 4
 * bits, so MUX is CTL[5:2]. Bit 11 is NOT part of the mux field -- PINGROUP()
 * names it egpio_present, and it is set on the four serial-engine lanes on this
 * board. Reading mux as an 11-bit field turns that flag into a phantom
 * "function 512", which is exactly the mistake the round-one readout exposed. */
#define KSHIM_G5_TLMM_MUX_SHIFT     2U
#define KSHIM_G5_TLMM_MUX_WIDTH     4U
#define KSHIM_G5_TLMM_MUX_MASK      (((1U << KSHIM_G5_TLMM_MUX_WIDTH) - 1U)                                      << KSHIM_G5_TLMM_MUX_SHIFT)
#define KSHIM_G5_TLMM_MUX_GPIO      0U
#define KSHIM_G5_TLMM_DRV_SHIFT     6U        /* drive strength                 */
#define KSHIM_G5_TLMM_OE_BIT        9U        /* output enable                  */
#define KSHIM_G5_TLMM_EGPIO_PRESENT 11U
#define KSHIM_G5_TLMM_EGPIO_ENABLE  12U

/* The same fields as masks, spelled by which register they live in, so a round
 * cannot borrow the wrong one. */
#define KSHIM_G5_TLMM_CTL_OE        (1U << KSHIM_G5_TLMM_OE_BIT)
#define KSHIM_G5_TLMM_IO_IN         (1U << KSHIM_G5_TLMM_IN_BIT)
#define KSHIM_G5_TLMM_IO_OUT        (1U << KSHIM_G5_TLMM_OUT_BIT)

/* Pins the touch panel uses, with their function table index (0 is always
 * "gpio"). The vendor DT names the four bus lanes qup4_se0_l0..l3; upstream
 * collapses them into the single "qup4_se0" entry, and both mean mux value 1
 * on these pins. */
#define KSHIM_G5_TOUCH_PIN_RESET    66U       /* vendor tp_reset_gpio, pull-up   */
#define KSHIM_G5_TOUCH_PIN_INT      158U      /* vendor novatek,irq-gpio         */
#define KSHIM_G5_TOUCH_PIN_MISO     48U       /* qup4_se0_l0                     */
#define KSHIM_G5_TOUCH_PIN_MOSI     49U       /* qup4_se0_l1                     */
#define KSHIM_G5_TOUCH_PIN_CLK      50U       /* qup4_se0_l2                     */
#define KSHIM_G5_TOUCH_PIN_CS       51U       /* qup4_se0_l3                     */
#define KSHIM_G5_TOUCH_MUX_QUP4_SE0 1U

static inline bool kshim_g5_tlmm_pin_valid(uint32_t pin)
{
    return pin < KSHIM_G5_TLMM_PIN_MAX;
}

/* Register addresses for one pin's CTL / IO cell. */
static inline uintptr_t kshim_g5_tlmm_ctl(uint32_t pin)
{
    return (uintptr_t)(KSHIM_G5_TLMM_PIN_BANK + (uint64_t)pin * KSHIM_G5_TLMM_STRIDE
                       + KSHIM_G5_TLMM_CTL_OFF);
}

static inline uintptr_t kshim_g5_tlmm_io(uint32_t pin)
{
    return (uintptr_t)(KSHIM_G5_TLMM_PIN_BANK + (uint64_t)pin * KSHIM_G5_TLMM_STRIDE
                       + KSHIM_G5_TLMM_IO_OFF);
}

/* --- GCC: the serial engine that hosts the panel --------------------------
 * The panel hangs off spi@1a80000, which upstream calls spi19 and which is
 * QUPv4 wrap 4, serial engine 0. Its clock is one branch plus its rcg: there is
 * no separate m-ahb/s-ahb pair in this board's tree, unlike the older
 * generations the QUP resolver was written against.
 *
 * The clock *id* is only a per-driver enum and must never be translated between
 * the two trees:
 *   upstream  id 119 = GCC_QUPV3_WRAP4_S0_CLK   (clock-names "se")
 *   firmware  id 128                            (clock-names "se-clk")
 * Upstream's 128 is GCC_QUPV3_WRAP4_S4_CLK_SRC, a different engine entirely.
 * What is portable is the register offset, so that is what we carry.
 */
#define KSHIM_G5_SE_BASE   0x01A80000U        /* spi@1a80000 == wrap4 SE0     */
#define KSHIM_G5_SE_SIZE   0x4000U
#define KSHIM_G5_GCC_BASE  0x00100000U        /* qcom,kaanapali-gcc, 0x1f4200  */
#define KSHIM_G5_GCC_SIZE  0x1F4200U

/* clk_branch2 shape: one shared vote register per wrap, one halt register per
 * clock. Enabling sets this clock's bit in VOTE_REG; putting the value we found
 * back clears it again -- 层6b measured that on hardware: the vote cell is plain
 * read/write (0x04000000 written, 0x04000000 read back; 0 written, 0 read back).
 *
 * The branch does NOT report itself with its own enable bit. 层6b set bit 26 and
 * watched HALT_REG 65 times: bit 26 never appeared, while bit 31 -- the classic
 * BRANCH_HALT "disabled" flag, 0 == running -- dropped to 0 within the same
 * probe. So the status we wait for is BRANCH_HALT_BIT cleared, not ENABLE_BIT
 * set, and the same flag shape is what the parent rcg's cmd_rcgr uses
 * (RCH_HALT_BIT cleared == running). Upstream's BRANCH_HALT_VOTED tag tells us
 * which register to *vote* in; it does not tell us this board's answer bit. */
#define KSHIM_G5_GCC_WRAP4_VOTE_REG   0x52018U
#define KSHIM_G5_GCC_WRAP4_CORE_BIT   24U     /* gcc_qupv3_wrap4_core_clk      */
#define KSHIM_G5_GCC_WRAP4_CORE_2X_BIT 25U    /* gcc_qupv3_wrap4_core_2x_clk   */
#define KSHIM_G5_GCC_WRAP4_S0_BIT     26U     /* gcc_qupv3_wrap4_s0_clk        */
#define KSHIM_G5_GCC_WRAP4_CORE_HALT  0x23550U
#define KSHIM_G5_GCC_WRAP4_CORE_2X_HALT 0x23564U
#define KSHIM_G5_GCC_WRAP4_S0_HALT    0xA9004U
#define KSHIM_G5_GCC_WRAP4_S0_RCG     0xA9014U  /* cmd_rcgr of ..._s0_clk_src  */
#define KSHIM_G5_GCC_WRAP4_S0_RCG_WINDOW 0x3CU

/* rcg parents (gcc_parent_map_0) and the slot that gives the panel's speed. */
#define KSHIM_G5_RCG_PARENT_TCXO       0U
#define KSHIM_G5_RCG_PARENT_GPLL0_MAIN 1U
#define KSHIM_G5_RCG_PARENT_GPLL0_EVEN 6U
/* ftbl_gcc_qupv3_wrap1_s4_clk_src: 19200000 == TCXO, div 1, no M/N. */
#define KSHIM_G5_SE_RATE_19P2MHZ       19200000U
#define KSHIM_G5_SE_RATE_4P8MHZ_DIV    4U      /* 19200000 / 4 = 4800000        */

/* The status half of a clock branch, as this board answers it (层6b, real
 * hardware): bit 31 of the branch's halt register and of the parent rcg's
 * cmd_rcgr, set == halted, clear == running. */
#define KSHIM_G5_GCC_BRANCH_HALT_BIT 31U
#define KSHIM_G5_GCC_RCG_HALT_BIT    31U
/* What round five actually read while nothing was clocked, pinned as a test:
 * halt 0x88004000 (bit 31 set) and rcg 0x80000000 (halt_ctl set). 层6b saw the
 * running shapes halt 0x08004000 / rcg 0x00000000 with the vote held. */
#define KSHIM_G5_GCC_WRAP4_S0_HALT_HALTED   0x88004000U
#define KSHIM_G5_GCC_WRAP4_S0_RCG_HALTED    0x80000000U

/* --- The serial engine's own registers (spi@1a80000 = wrap4 SE0) ----------
 * Offsets are upstream v7.3-rc4 include/linux/soc/qcom/geni-se.h (sha256
 * 30f381b699634b240854f4a1f6f73f7418308f32255befbadbfd90f790e454a6) and
 * drivers/spi/spi-geni-qcom.c (sha256 729cfb397367c028b4657fa7a213a6f9a71de8a9f89d7c9b54aa5187469aa73d).
 * CrDK's DebugUartLib reads the same 0x68 with the same bits 15:8 protocol
 * field (GEN_MSK(15, 8)), which is the independent cross-check that this
 * engine speaks the QUPv3 register family at all. 层6c only *reads* these; the
 * round that writes them is the one that drives the panel. */
#define KSHIM_G5_SE_GENERAL_CFG      0x0010U
#define KSHIM_G5_SE_GENI_STATUS      0x0040U
#define KSHIM_G5_SE_CLK_CTRL_RO      0x0060U
#define KSHIM_G5_SE_IF_DISABLE_RO    0x0064U
#define KSHIM_G5_SE_FW_REVISION_RO   0x0068U   /* protocol field = bits 15:8 */
#define KSHIM_G5_SE_SPI_CPHA         0x0224U
#define KSHIM_G5_SE_SPI_CPOL         0x0230U
#define KSHIM_G5_SE_DMA_MODE_EN      0x0258U   /* 0 == FIFO/PIO, 1 == DMA    */
#define KSHIM_G5_SE_SPI_WORD_LEN     0x0268U   /* bits 9:0                   */
#define KSHIM_G5_SE_M_CMD_CTRL       0x0604U   /* 0 == master idle           */
#define KSHIM_G5_SE_M_IRQ_STATUS     0x0610U
#define KSHIM_G5_SE_S_CMD_CTRL       0x0634U   /* 0 == secondary idle        */
#define KSHIM_G5_SE_S_IRQ_STATUS     0x0640U
#define KSHIM_G5_SE_TX_FIFO_STATUS   0x0800U
#define KSHIM_G5_SE_RX_FIFO_STATUS   0x0804U   /* bits 4:0 = words in RX FIFO */
#define KSHIM_G5_SE_FW_PROTOCOL_MSK  0xFF00U
#define KSHIM_G5_SE_FW_PROTOCOL_SHFT 8U
/* The interface-control half of the same engine, from upstream qcom-geni-se.c.
 * 层6d proved the SE's read-only status cell (0x64) does NOT follow
 * SE_GENI_DMA_MODE_EN, so if the FIFO interface is switchable on this silicon
 * the switch is here: SE_GENI_CLK_CTRL / SE_DMA_IF_EN / SE_FIFO_IF_DISABLE.
 * The device tree hands this engine reg=<0x1a80000 0x4000>, which holds these
 * offsets, while its wrapper (qcom,qupv3_4_geni_se@1ac0000) is only +0x2000
 * and cannot -- which is why we read them from the SE window. */
#define KSHIM_G5_SE_M_FW_REVISION      0x1000U
#define KSHIM_G5_SE_CLK_CTRL           0x2000U
#define KSHIM_G5_SE_DMA_IF_EN          0x2004U
#define KSHIM_G5_SE_FIFO_IF_DISABLE    0x2008U
/* Everything 层6c/6e reads has to fit the window the device tree declares; the
 * largest offset in the list is 0x2008 and this board declares 0x4000. */
#define KSHIM_G5_SE_OBS_HIGHEST_OFF  0x2008U

static inline uint32_t kshim_g5_gcc_vote_mask(uint32_t bit)
{
    return 1U << bit;
}

static inline bool kshim_g5_gcc_branch_running(uint32_t halt_value)
{
    return (halt_value & (1U << KSHIM_G5_GCC_BRANCH_HALT_BIT)) == 0U;
}

static inline bool kshim_g5_gcc_rcg_running(uint32_t cmd_rcgr)
{
    return (cmd_rcgr & (1U << KSHIM_G5_GCC_RCG_HALT_BIT)) == 0U;
}
