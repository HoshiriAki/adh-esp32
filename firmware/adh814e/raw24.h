/*
 * raw24.h  --  RAW24 diagnostic output mode
 *
 * WHAT THIS IS
 * ---------------------------------------------------------------------------
 * A host may submit one complete 24-bit word and have the firmware drive the
 * three 74HC595s with exactly that word, for a bounded hold time, then
 * release.  Nothing else: no address resolver, no driver-map polarity table,
 * no business profile.  It is the black-box probe the E87 route asks for.
 *
 * MASK SEMANTICS (deliberately literal)
 *   mask bit n = 1  ->  595 output Qn HIGH
 *   mask bit n = 0  ->  595 output Qn LOW
 * This describes the SHIFT-REGISTER output only.  It is not a lock state, an
 * energised channel, or a MOS on/off claim.  The downstream polarity is
 * measured per channel (E63-E67: P-MOS go to about -1.8 V VGS; E69-E71:
 * N-MOS fall from about 2.13 V toward 0.4-0.65 V).
 *
 * WHY IT NEEDS ITS OWN HOLD ENVELOPE
 *   The shipped safety contract caps a business unlock at 500 ms and rejects
 *   anything longer.  RAW24 exists to hold a static pattern while a meter is
 *   read, which needs longer.  It gets its own ceiling (5 s), and it is
 *   accepted only while the output machine is IDLE and no business pulse is
 *   running.  The 500 ms business ceiling is NOT relaxed.
 *
 * SAFETY CONTRACT
 *   - RAW24 and the business profiles are mutually exclusive.
 *   - A host may not start RAW24 during a pulse or the post-pulse cooldown.
 *   - Business unlock/jog/profile commands are refused while RAW24 holds.
 *   - Timer0 counts the hold down; expiry disables the 595 outputs from the
 *     interrupt, exactly like the unlock cut.
 *   - Release uses the verified 595 output-disable path (/OE), NOT "write
 *     0x000000 and call it safe" -- see docs/HARDWARE_MAPPING.md 5.1: with
 *     the bit low the Q9 gate still sits near 2.13 V, so an all-zero word is
 *     an ASSUMPTION about the MOS state, not a measurement.
 *   - ESTOP (0x0102) still cuts immediately and also clears RAW24.
 */
#ifndef RAW24_H
#define RAW24_H

#include <stdint.h>
#include "board_config.h"

/* Only the low 24 bits of a submitted word exist on this board. */
#define RAW24_MASK_LIMIT        0x00FFFFFFUL

/* Hold-time envelope.  Default 1 s, hard ceiling 5 s. */
#define RAW24_HOLD_MIN_MS       BOARD_RAW24_HOLD_MIN_MS
#define RAW24_HOLD_MAX_MS       BOARD_RAW24_HOLD_MAX_MS
#define RAW24_HOLD_DEFAULT_MS   BOARD_RAW24_HOLD_DEFAULT_MS

/* Result codes */
#define RAW24_OK                0
#define RAW24_ERR_BUSY          1   /* pulse running, cooling, or already held */
#define RAW24_ERR_MASK          2   /* bits above 23 set                       */
#define RAW24_ERR_HOLD          3   /* hold outside MIN..MAX                   */

/** Reset to "not holding", restore the default hold time. */
void raw24_init(void);

/**
 * Drive the chain with `mask` for `hold_ms` and start the countdown.
 *
 * @param mask     24-bit word, written literally to the shift registers
 * @param hold_ms  0 = use the current default; otherwise MIN..MAX
 * @return RAW24_OK or RAW24_ERR_*
 */
uint8_t raw24_apply(uint32_t mask, uint16_t hold_ms);

/** Release now: disable the outputs and relatch the configured idle word. */
void raw24_release(void);

/**
 * 1 ms countdown body, called from the Timer0 interrupt wrapper in main.c.
 * On expiry it disables the 595 outputs immediately, from the ISR, so the
 * main loop cannot extend the hold.
 */
void raw24_tick(void);

/** @return 1 while a RAW24 word is being held. */
uint8_t raw24_active(void);

/** @return the currently driven word (0 when not holding). */
uint32_t raw24_mask(void);

/** @return milliseconds left in the hold (0 when not holding). */
uint16_t raw24_remain_ms(void);

/** @return the default hold applied when a request passes 0. */
uint16_t raw24_hold_default_ms(void);

/** @return the hard hold ceiling, for guest tools to read back. */
uint16_t raw24_hold_max_ms(void);

#endif /* RAW24_H */
