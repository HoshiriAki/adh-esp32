/*
 * hc595_matrix.c  --  3 x 74HC595 bit-banged driver for the lock matrix
 *
 * Target: STC8G2K48S4 @ 24 MHz (1T core), SDCC mcs51 small model.
 *
 * Measured mapping (see board_config.h):
 *      SER   P0.2  (U3 pin 45)  -> U8 pin 14
 *      /OE   P0.3  (U3 pin 46)  -> U8 pin 13   (active LOW)
 *      RCLK  P0.4  (U3 pin 47)  -> U8 pin 12
 *      SRCLK P5.2  (U3 pin 48)  -> U8 pin 11
 *
 * Note: on the LQFP48 package pin 48 is P5.2; P0.5 is pin 2.  The mapping
 * above was verified against the STC8G series manual, section 2.4.2.
 *
 * Shift order is MSB first: bit23 leaves the MCU first, travels furthest down
 * the daisy chain and finishes on Q7' of the last device.  Consequently bit0
 * ends up on the device nearest the MCU.
 */
#include "hc595_matrix.h"

/* Two NOPs give the 74HC595 ample setup/hold margin even at 24 MHz.
 * (A 74HC595 needs 20 ns; two NOPs at 24 MHz are already ~83 ns each.) */
#define HC595_NOP_DELAY()      do { __asm nop __endasm; __asm nop __endasm; } while (0)

/* ------------------------------------------------------------------ */
void hc595_outputs_disable(void)
{
    HC595_OE_DISABLE();
}

/* ------------------------------------------------------------------ */
void hc595_write(uint32_t pattern)
{
    uint8_t i;
    uint32_t mask;

    /* 1) Cut the outputs BEFORE touching the shift register, so a
     *    half-shifted word can never reach the ULN2003A. */
    HC595_OE_DISABLE();

    HC595_SRCLK_LOW();
    HC595_RCLK_LOW();

    /* 2) Shift 24 bits, MSB first. */
    mask = (uint32_t)1UL << (BOARD_595_BIT_COUNT - 1);
    for (i = 0; i < BOARD_595_BIT_COUNT; i++) {
        if (pattern & mask)
            HC595_SER_HIGH();
        else
            HC595_SER_LOW();

        HC595_NOP_DELAY();
        HC595_SRCLK_HIGH();
        HC595_NOP_DELAY();
        HC595_SRCLK_LOW();

        mask >>= 1;
    }

    /* 3) Latch the finished word. */
    HC595_RCLK_HIGH();
    HC595_NOP_DELAY();
    HC595_RCLK_LOW();

    /* 4) Only now let the drivers see the new state. */
    HC595_OE_ENABLE();
}

/* ------------------------------------------------------------------ */
void hc595_force_off(uint32_t idle_pattern)
{
    uint8_t  i;
    uint32_t mask;

    /* Immediate hardware cut: one port bit, no function call. */
    HC595_OE_DISABLE();
    HC595_SER_LOW();
    HC595_SRCLK_LOW();
    HC595_RCLK_LOW();

    /* Shift out the caller's idle word, MSB first.  Written as a plain loop
     * so this routine is safe both from main() and (in principle) from an
     * interrupt context. */
    mask = (uint32_t)1UL << (BOARD_595_BIT_COUNT - 1);
    for (i = 0; i < BOARD_595_BIT_COUNT; i++) {
        if (idle_pattern & mask)
            HC595_SER_HIGH();
        else
            HC595_SER_LOW();
        HC595_SRCLK_HIGH();
        HC595_NOP_DELAY();
        HC595_SRCLK_LOW();
        mask >>= 1;
    }

    HC595_RCLK_HIGH();
    HC595_NOP_DELAY();
    HC595_RCLK_LOW();

#if BOARD_595_OE_IDLE_ACTIVE
    /* Actively drive all ULN2003A inputs to their idle level: 74HC595 outputs
     * have a defined level, which is strictly safer than leaving them
     * high-impedance. */
    HC595_OE_ENABLE();
#endif
}

/* ------------------------------------------------------------------ */
void hc595_init_off(void)
{
    /* Port modes, push-pull:
     *   PxM1:PxM0 = 00 quasi-bidirectional, 01 push-pull,
     *               10 input only,        11 open drain
     * Only the bits actually used are touched. */
    P0M1 &= (uint8_t)~0x1C;      /* P0.2 / P0.3 / P0.4 -> M1 = 0            */
    P0M0 |= (uint8_t)0x1C;       /* P0.2 / P0.3 / P0.4 -> push-pull         */
    P5M1 &= (uint8_t)~0x04;      /* P5.2 (SRCLK)        -> M1 = 0           */
    P5M0 |= (uint8_t)0x04;       /* P5.2 (SRCLK)        -> push-pull        */

    /* Defined idle levels BEFORE anything else can drive the chain. */
    HC595_OE_DISABLE();
    HC595_SER_LOW();
    HC595_SRCLK_LOW();
    HC595_RCLK_LOW();

    /* Clear and latch the whole chain.  At init time the polarity table has
     * not been touched yet, so its state is unknown to this function; the
     * caller (main) calls hc595_init_off() first and drv_polarity_reset()
     * immediately after, and both agree on the active-high default. */
    hc595_force_off(0x000000UL);
}
