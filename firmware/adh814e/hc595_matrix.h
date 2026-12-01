/*
 * hc595_matrix.h  --  3 x 74HC595 (24 outputs) bit-banged driver
 *
 * All output changes go through hc595_write(), which always drives /OE to the
 * disabling level first, shifts the new pattern in, latches it, and only then
 * re-enables the outputs.  A partially shifted word can therefore never reach
 * the ULN2003A inputs.
 *
 * The pin-level macros live in this header so that the safety ISR
 * (timer_safety.c) can shut the outputs down without calling any function
 * that would be shared with the main context.
 */
#ifndef HC595_MATRIX_H
#define HC595_MATRIX_H

#include <stdint.h>
#include "board_config.h"

/* ------------------------------------------------------------------ */
/* Pin level macros (single source of truth for polarity)             */
/* ------------------------------------------------------------------ */
#define HC595_SER_HIGH()     (BOARD_PIN_595_SER   = 1)
#define HC595_SER_LOW()      (BOARD_PIN_595_SER   = 0)
#define HC595_SRCLK_HIGH()   (BOARD_PIN_595_SRCLK = 1)
#define HC595_SRCLK_LOW()    (BOARD_PIN_595_SRCLK = 0)
#define HC595_RCLK_HIGH()    (BOARD_PIN_595_RCLK  = 1)
#define HC595_RCLK_LOW()     (BOARD_PIN_595_RCLK  = 0)

#if BOARD_595_HAS_OE
#  if BOARD_595_OE_ACTIVE_LOW
#    define HC595_OE_DISABLE()   (BOARD_PIN_595_OE = 1)   /* high = Hi-Z */
#    define HC595_OE_ENABLE()    (BOARD_PIN_595_OE = 0)   /* low  = drive */
#  else
#    define HC595_OE_DISABLE()   (BOARD_PIN_595_OE = 0)
#    define HC595_OE_ENABLE()    (BOARD_PIN_595_OE = 1)
#  endif
#else
#  define HC595_OE_DISABLE()     do { } while (0)
#  define HC595_OE_ENABLE()      do { } while (0)
#endif

/* Idle state of the output enable.
 *   1 (recommended) : keep /OE active with an all-zero word latched, so the
 *                     74HC595 actively pulls every ULN2003A input low.  A
 *                     floating ULN2003A input is not guaranteed to be "off",
 *                     an actively-driven low is.
 *   0              : hold /OE in the disabling state while idle (Hi-Z).
 */
#define BOARD_595_OE_IDLE_ACTIVE    1

/* ------------------------------------------------------------------ */
/* API                                                                */
/* ------------------------------------------------------------------ */

/**
 * Bring the chain to the "all outputs off" state and configure the port pins.
 * Must be the first hardware initialisation performed by main().
 */
void hc595_init_off(void);

/** Drive /OE to its disabling level (one port bit, interrupt safe). */
void hc595_outputs_disable(void);

/**
 * Shift out a 24-bit pattern, latch it, then enable the outputs.
 */
void hc595_write(uint32_t pattern);

/**
 * Force the unconditional safe state: /OE off, `idle_pattern` shifted and
 * latched, then /OE restored according to BOARD_595_OE_IDLE_ACTIVE.
 *
 * The pattern is a PARAMETER, not a hard-coded zero, because "all zero" is
 * only the safe state when every driver channel is active-high.  Once a
 * channel is configured active-low its idle level is 1, and blindly latching
 * zeros would ENERGISE it.  Callers pass the pattern produced by
 * drv_idle_pattern() / safety_idle_pattern().
 *
 * Safe to call at any time and from any context.
 */
void hc595_force_off(uint32_t idle_pattern);

#endif /* HC595_MATRIX_H */
