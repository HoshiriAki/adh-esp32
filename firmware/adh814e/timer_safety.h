/*
 * timer_safety.h  --  hardware-timed unlock pulse limiter & state machine
 *
 * Safety contract (mirrors section 二 of the requirement):
 *  1. Timer0 runs a free 1 ms tick.  The unlock pulse length is counted down
 *     ONLY by that hardware timer; the main loop cannot extend it.
 *  2. BOARD_PULSE_MAX_MS (500 ms) is a compile-time ceiling.  Requests above
 *     it are rejected (not silently clamped) so a broken host cannot slowly
 *     creep the limit up.
 *  3. Exactly one cell may be energised at a time; a second request while
 *     busy fails with LOCK_RES_BUSY.
 *  4. After every pulse the machine sits in LOCK_STATE_COOLING for
 *     BOARD_COOLDOWN_MS before accepting a new unlock.
 *  5. When the counter reaches zero the outputs are cut inside the ISR.
 */
#ifndef TIMER_SAFETY_H
#define TIMER_SAFETY_H

#include <stdint.h>
#include "board_config.h"

typedef enum {
    LOCK_STATE_IDLE    = 0,   /* ready, outputs off                          */
    LOCK_STATE_UNLOCKING = 1, /* a pulse is in progress                      */
    LOCK_STATE_COOLING = 2    /* forced off-time after a pulse               */
} lock_state_t;

/* "last unlock result" codes returned in the status frame */
typedef enum {
    LOCK_RES_NONE      = 0x00, /* no unlock since power-up                   */
    LOCK_RES_OK        = 0x01, /* pulse completed at the requested length    */
    LOCK_RES_BUSY      = 0x02, /* a pulse / cooldown was still in progress   */
    LOCK_RES_RANGE     = 0x03, /* row/column/cell/bit out of range           */
    LOCK_RES_PULSE     = 0x04, /* pulse length outside 100..500 ms           */
    LOCK_RES_MAP       = 0x05, /* mapping table invalid, unlock refused      */
    LOCK_RES_ABORTED   = 0x06  /* pulse cut short by an emergency stop       */
} lock_result_t;

/* ------------------------------------------------------------------ */
/* Initialisation / housekeeping                                      */
/* ------------------------------------------------------------------ */

/** Configure Timer0 for the 1 ms tick (must be called after hc595_init_off). */
void safety_init(void);

/**
 * The 1 ms tick body, called from the Timer0 interrupt wrapper in main.c.
 * Decrements the pulse / cooldown / silence counters and -- this is the
 * point of the whole design -- cuts the outputs the moment the pulse ends.
 */
void safety_timer_tick(void);

/** Feed the hardware watchdog.  Called only from the healthy main loop. */
void safety_wdt_feed(void);

/** Start the hardware watchdog (cannot be stopped afterwards). */
void safety_wdt_start(void);

/** @return the free-running 1 ms tick counter (wraps naturally). */
uint32_t safety_millis(void);

/* ------------------------------------------------------------------ */
/* Lock control                                                       */
/* ------------------------------------------------------------------ */

/**
 * Request one unlock pulse.
 *
 * @param pattern   24-bit 74HC595 word to drive (built by matrix_map.c)
 * @param pulse_ms  requested pulse, must be BOARD_PULSE_MIN_MS..MAX_MS
 * @return          LOCK_RES_OK on acceptance, otherwise the error code.
 *
 * On acceptance the outputs are energised immediately and Timer0 will cut
 * them when the countdown reaches zero.
 */
uint8_t safety_request_unlock(uint32_t pattern, uint16_t pulse_ms);

/**
 * Emergency all-off: cut the outputs right now, abort any pulse and reset the
 * machine to LOCK_STATE_IDLE (the cooldown is also cleared, because an
 * emergency stop is not a normal pulse).
 *
 * NOTE: this is a LOGICAL all-off.  It cuts the 74HC595 and latches every
 * channel at its idle level, but it does NOT isolate the lock power rail.
 * See docs/BENCH_TEST_PLAN.md, section "ESTOP is not a power disconnect".
 */
void safety_emergency_off(void);

/* ------------------------------------------------------------------ */
/* Idle word                                                          */
/* ------------------------------------------------------------------ */

/**
 * Set the 24-bit word that every "all off" path must latch.
 *
 * Must be called whenever the per-channel polarity table changes, otherwise
 * the ISR cut and the ESTOP path would latch a word that energises any
 * active-low channel.  The default after safety_init() is 0x000000, which is
 * correct for the active-high board this firmware shipped against.
 */
void safety_set_idle_pattern(uint32_t pattern);

/** @return the idle word currently used by the cut paths. */
uint32_t safety_idle_pattern(void);

/**
 * @return 1 when the periodic idle refresh may relatch the idle word.
 *
 * The safety layer does not know about RAW24, so it asks instead of
 * branching on it.  main.c wires this to "no RAW24 hold is active".  While a
 * RAW24 word is held the refresh must stay silent, otherwise it would
 * overwrite the host's mask with the idle word every 500 ms.
 */
uint8_t safety_idle_refresh_permitted(void);

/** @return the current machine state. */
lock_state_t safety_state(void);

/** @return milliseconds left in the current pulse / cooldown (0 when idle). */
uint16_t safety_remaining_ms(void);

/* ------------------------------------------------------------------ */
/* Inter-frame silence timer (used for Modbus RTU 3.5-char delimiting) */
/* ------------------------------------------------------------------ */

/** (Re)start the millisecond silence countdown (called from the RX ISR). */
void safety_silence_load(uint8_t ms);

/** @return 1 once the silence countdown has reached zero. */
uint8_t safety_silence_expired(void);

/**
 * Non-blocking safety supervisor, called from the main loop.
 * Verifies that the outputs are really at the OFF level whenever the machine
 * is idle and re-latches the OFF word if the chain was disturbed.
 */
void safety_service(void);

/** @return the code describing the most recent unlock attempt. */
uint8_t safety_last_result(void);

/** Override the stored result code (used by the protocol layer). */
void safety_set_result(uint8_t r);

/** @return 1 if the current boot was caused by a watchdog overflow. */
uint8_t safety_wdt_reset_seen(void);

#endif /* TIMER_SAFETY_H */
