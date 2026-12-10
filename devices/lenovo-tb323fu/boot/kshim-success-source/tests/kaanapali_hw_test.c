/* SPDX-License-Identifier: MIT */
/*
 * The kaanapali hardware table is the thing standing between round two and a
 * board that never comes back. These assertions exist so a transcription slip
 * fails on a host instead of on the tablet: every address and bit here was
 * read out of the upstream driver that runs on this exact board, and the
 * round-one probe already proved what trusting the firmware tree's base alone
 * does (it lands 1 MiB below every pin register).
 */
#include <kaanapali_hw.h>

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

/* Clearing the halt flag is the only difference between the two shapes 层6b
 * read on this board with the vote held and with it withdrawn. */
#define RUNNING_SHAPE(halted) ((halted) & ~0x80000000U)

static void test_tlmm_bank(void)
{
    /* Upstream: pinctrl@f100000, REG_SIZE 0x1000, ctl at +0, io at +4. */
    assert(KSHIM_G5_TLMM_PIN_BANK == 0xF100000U);
    assert(kshim_g5_tlmm_ctl(KSHIM_G5_TOUCH_PIN_RESET) == 0xF142000U);
    assert(kshim_g5_tlmm_io(KSHIM_G5_TOUCH_PIN_RESET) == 0xF142004U);
    assert(kshim_g5_tlmm_ctl(KSHIM_G5_TOUCH_PIN_INT) == 0xF19E000U);
    assert(kshim_g5_tlmm_io(KSHIM_G5_TOUCH_PIN_INT) == 0xF19E004U);
    assert(kshim_g5_tlmm_ctl(KSHIM_G5_TOUCH_PIN_MISO) == 0xF130000U);
    assert(kshim_g5_tlmm_ctl(KSHIM_G5_TOUCH_PIN_CS) == 0xF133000U);
    assert(kshim_g5_tlmm_io(KSHIM_G5_TOUCH_PIN_CLK) == 0xF132004U);

    /* The trap, kept as a test so nobody re-invents it: taking the firmware
     * node's reg base as the pin bank silently produces addresses one megabyte
     * low. Those are exactly the values the round-one probe published. */
    assert(KSHIM_G5_TLMM_FIRMWARE_BASE + KSHIM_G5_TOUCH_PIN_RESET * KSHIM_G5_TLMM_STRIDE
               + KSHIM_G5_TLMM_IO_OFF == 0xF042004U);
    assert(kshim_g5_tlmm_io(KSHIM_G5_TOUCH_PIN_RESET) != 0xF042004U);

    /* Every pin we touch has to be inside the controller's own view. */
    assert(kshim_g5_tlmm_pin_valid(KSHIM_G5_TOUCH_PIN_INT));
    assert(kshim_g5_tlmm_pin_valid(217U));     /* the UFS reset output exists   */
    assert(!kshim_g5_tlmm_pin_valid(KSHIM_G5_TLMM_PIN_MAX));
}

static void test_gcc_qup4_se0(void)
{
        /* One shared vote pair for the whole wrap, one halt register per clock. */
    assert(kshim_g5_gcc_vote_mask(KSHIM_G5_GCC_WRAP4_CORE_BIT) == 0x01000000U);
    assert(kshim_g5_gcc_vote_mask(KSHIM_G5_GCC_WRAP4_CORE_2X_BIT) == 0x02000000U);
    assert(kshim_g5_gcc_vote_mask(KSHIM_G5_GCC_WRAP4_S0_BIT) == 0x04000000U);

    /* Registers must be inside the GCC window the device tree declares, or the
     * resolver's bounds check has to reject the whole idea of writing them. */
    assert(KSHIM_G5_GCC_WRAP4_VOTE_REG + 4 < KSHIM_G5_GCC_SIZE);
    assert(KSHIM_G5_GCC_WRAP4_S0_HALT < KSHIM_G5_GCC_SIZE);
    assert(KSHIM_G5_GCC_WRAP4_S0_RCG + KSHIM_G5_GCC_WRAP4_S0_RCG_WINDOW <= KSHIM_G5_GCC_SIZE);
    assert(KSHIM_G5_GCC_WRAP4_CORE_HALT < KSHIM_G5_GCC_SIZE);

    /* 层6b on hardware: the branch answers with bit 31 of its own halt
     * register (0 == running), not with its vote bit, and the parent rcg uses
     * the same shape. Pin the two readings this board actually gave us so a
     * future edit cannot quietly go back to watching bit 26. */
    assert(KSHIM_G5_GCC_BRANCH_HALT_BIT == 31U);
    assert(!kshim_g5_gcc_branch_running(KSHIM_G5_GCC_WRAP4_S0_HALT_HALTED));
    assert(kshim_g5_gcc_branch_running(RUNNING_SHAPE(KSHIM_G5_GCC_WRAP4_S0_HALT_HALTED)));
    assert(!kshim_g5_gcc_rcg_running(KSHIM_G5_GCC_WRAP4_S0_RCG_HALTED));
    assert(kshim_g5_gcc_rcg_running(0x00000000U));

    /* The panel's speed is an undivided TCXO slot; the 4.8 MHz the Android
     * trial asks for is that same slot divided by 4. */
    assert(KSHIM_G5_SE_RATE_19P2MHZ / KSHIM_G5_SE_RATE_4P8MHZ_DIV == 4800000U);
    assert(KSHIM_G5_SE_BASE == 0x01A80000U && KSHIM_G5_SE_SIZE == 0x4000U);
}

static void test_mux_and_bits(void)
{
    /* PINGROUP(): function select starts at bit 2 and is wide enough for the
     * twelve entries; "gpio" is always index 0. */
    /* 12 functions with mux_bit 2 -> a 4-bit field at CTL[5:2]; bit 11 is
     * egpio_present, which the real CTL of gpio48..51 has set. Masking wider
     * than 4 bits turns that flag into a phantom "function 512". */
    assert(KSHIM_G5_TLMM_MUX_WIDTH == 4U);
    assert(KSHIM_G5_TLMM_MUX_MASK == (0xFU << 2));
    assert(((uint32_t)KSHIM_G5_TOUCH_MUX_QUP4_SE0 << KSHIM_G5_TLMM_MUX_SHIFT) == 0x00000004U);
    /* The value the round-one read-back actually returned for gpio48..51:
     * egpio_present plus a cleared mux, i.e. still plain GPIO. */
    assert(((0x00000801U & KSHIM_G5_TLMM_MUX_MASK) >> KSHIM_G5_TLMM_MUX_SHIFT)
           == KSHIM_G5_TLMM_MUX_GPIO);
    assert((0x00000801U >> KSHIM_G5_TLMM_EGPIO_PRESENT) & 1U);
    assert(KSHIM_G5_TLMM_OUT_BIT == 1U && KSHIM_G5_TLMM_OE_BIT == 9U);
    assert(KSHIM_G5_TLMM_DRV_SHIFT == 6U && KSHIM_G5_TLMM_PULL_BIT == 0U);
}

int main(void)
{
    test_tlmm_bank();
    test_gcc_qup4_se0();
    test_mux_and_bits();
    printf("kaanapali_hw_test: PASS\n");
    return 0;
}
