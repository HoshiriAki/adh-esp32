/*
 * raw24.c  --  RAW24 diagnostic output mode
 *
 * See raw24.h for the contract.  Kept small on purpose: it owns a word, a
 * countdown and the release path, nothing else.
 *
 * LAYERING NOTE
 * The three shift-register entry points are declared here instead of being
 * pulled in via hc595_matrix.h, because that header expands the SFR pin
 * macros and is therefore not host-safe.  The host test build provides its
 * own definitions of these three symbols in tests/test_stubs.c.
 */
#include "raw24.h"
#include "timer_safety.h"

void     hc595_write(uint32_t pattern);
void     hc595_force_off(uint32_t idle_pattern);
void     hc595_outputs_disable(void);

/* All state lives in xdata: the 8051 has ~128 bytes of directly addressable
 * RAM shared with the stack (see Makefile). */
static volatile __xdata uint8_t  s_active;
static volatile __xdata uint32_t s_mask;
static volatile __xdata uint16_t s_remain_ms;

static __xdata uint16_t s_hold_default_ms;

/* ------------------------------------------------------------------ */
void raw24_init(void)
{
    s_active = 0;
    s_mask = 0;
    s_remain_ms = 0;
    s_hold_default_ms = RAW24_HOLD_DEFAULT_MS;
}

/* ------------------------------------------------------------------ */
uint8_t raw24_apply(uint32_t mask, uint16_t hold_ms)
{
    if (mask & ~RAW24_MASK_LIMIT)
        return RAW24_ERR_MASK;

    if (hold_ms == 0)
        hold_ms = s_hold_default_ms;
    if (hold_ms < RAW24_HOLD_MIN_MS || hold_ms > RAW24_HOLD_MAX_MS)
        return RAW24_ERR_HOLD;

    /* Mutual exclusion with the business output path.  LOCK_STATE_IDLE is
     * true only when no pulse runs and the cooldown has expired. */
    if (safety_state() != LOCK_STATE_IDLE)
        return RAW24_ERR_BUSY;
    if (s_active)
        return RAW24_ERR_BUSY;

    /* Arm the state BEFORE driving, so a tick that lands mid-write already
     * counts against this hold rather than seeing "active but no deadline". */
    s_mask = mask & RAW24_MASK_LIMIT;
    s_remain_ms = hold_ms;
    s_active = 1;

    /* Literal write: no resolver, no polarity table, no profile. */
    hc595_write(s_mask);
    return RAW24_OK;
}

/* ------------------------------------------------------------------ */
void raw24_release(void)
{
    if (!s_active)
        return;

    /* 1) Immediate hardware cut.  This is the same /OE disable the unlock cut
     *    uses; it is the part that is actually verified to stop the drivers. */
    hc595_outputs_disable();

    /* 2) Put the chain back at the configured idle word so every ULN input
     *    has a defined level instead of floating.  This does NOT prove the
     *    MOS switches are off -- see raw24.h. */
    hc595_force_off(safety_idle_pattern());

    s_active = 0;
    s_mask = 0;
    s_remain_ms = 0;
}

/* ------------------------------------------------------------------ */
void raw24_tick(void)
{
    if (!s_active)
        return;

    if (s_remain_ms != 0)
        s_remain_ms--;

    if (s_remain_ms == 0) {
        /* Hold expired.  Cut from the interrupt so the main loop cannot
         * extend it.  The main loop's idle refresh relatches the idle word a
         * moment later; between the two the outputs are disabled. */
        hc595_outputs_disable();
        s_active = 0;
        s_mask = 0;
    }
}

/* ------------------------------------------------------------------ */
uint8_t raw24_active(void)
{
    return s_active;
}

uint32_t raw24_mask(void)
{
    return s_active ? s_mask : 0UL;
}

uint16_t raw24_remain_ms(void)
{
    return s_active ? s_remain_ms : 0;
}

uint16_t raw24_hold_default_ms(void)
{
    return s_hold_default_ms;
}

uint16_t raw24_hold_max_ms(void)
{
    return RAW24_HOLD_MAX_MS;
}
