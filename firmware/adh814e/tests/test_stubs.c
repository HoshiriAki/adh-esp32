/*
 * test_stubs.c  --  stand-ins for the hardware-dependent safety module
 *
 * Keeps exactly the observable behaviour the protocol layer relies on, and
 * records what the protocol asked the hardware to do.
 */
#include <string.h>
#include "timer_safety.h"
#include "matrix_map.h"
#include "test_stubs.h"

static lock_state_t s_state;
static uint32_t     s_pattern;
static uint16_t     s_pulse;
static uint8_t      s_estop_calls;
static uint8_t      s_last_result;
static uint32_t     s_ms;
static uint32_t     s_idle_pattern;
static uint32_t     s_chain_word;      /* what the 595 chain currently holds */
static uint8_t      s_chain_oe_off;    /* 1 = /OE disabled (outputs cut)     */
static uint32_t     s_write_count;

void stubs_reset(void)
{
    s_state = LOCK_STATE_IDLE;
    s_pattern = 0;
    s_pulse = 0;
    s_estop_calls = 0;
    s_last_result = LOCK_RES_NONE;
    s_ms = 0;
    s_idle_pattern = 0;
    s_chain_word = 0;
    s_chain_oe_off = 0;
    s_write_count = 0;
}

uint32_t stubs_chain_word(void)    { return s_chain_word; }
uint8_t  stubs_chain_oe_off(void)  { return s_chain_oe_off; }
uint32_t stubs_write_count(void)   { return s_write_count; }

/* ---- 74HC595 entry points, faked for the host ---- */
void hc595_write(uint32_t pattern)
{
    s_chain_oe_off = 0;
    s_chain_word = pattern & 0x00FFFFFFUL;
    s_write_count++;
}

void hc595_force_off(uint32_t idle_pattern)
{
    s_chain_oe_off = 0;
    s_chain_word = idle_pattern & 0x00FFFFFFUL;
    s_write_count++;
}

void hc595_outputs_disable(void)
{
    s_chain_oe_off = 1;
}

void stubs_set_state(lock_state_t s)
{
    s_state = s;
}

uint32_t stubs_last_pattern(void) { return s_pattern; }
uint16_t stubs_last_pulse(void)   { return s_pulse; }
uint8_t  stubs_state(void)        { return (uint8_t)s_state; }
uint8_t  stubs_estop_calls(void)  { return s_estop_calls; }

/* ---- the safety API, reimplemented on the host ---- */
uint8_t safety_request_unlock(uint32_t pattern, uint16_t pulse_ms)
{
    if (pulse_ms < BOARD_PULSE_MIN_MS || pulse_ms > BOARD_PULSE_MAX_MS) {
        s_last_result = LOCK_RES_PULSE;
        return LOCK_RES_PULSE;
    }
    if (pattern == s_idle_pattern) {
        s_last_result = LOCK_RES_RANGE;
        return LOCK_RES_RANGE;
    }
    if (s_state != LOCK_STATE_IDLE) {
        s_last_result = LOCK_RES_BUSY;
        return LOCK_RES_BUSY;
    }
    s_state = LOCK_STATE_UNLOCKING;
    s_pattern = pattern;
    s_pulse = pulse_ms;
    s_last_result = LOCK_RES_OK;
    return LOCK_RES_OK;
}

void safety_emergency_off(void)
{
    s_estop_calls++;
    s_state = LOCK_STATE_IDLE;
    s_pattern = 0;
}

lock_state_t safety_state(void)          { return s_state; }
uint16_t     safety_remaining_ms(void)   { return 0; }
uint8_t      safety_last_result(void)    { return s_last_result; }
void         safety_set_result(uint8_t r){ s_last_result = r; }
uint8_t      safety_wdt_reset_seen(void) { return 0; }
uint32_t     safety_millis(void)         { return s_ms; }

void     safety_set_idle_pattern(uint32_t p) { s_idle_pattern = p; }
uint32_t safety_idle_pattern(void)           { return s_idle_pattern; }

/* The real implementation lives in timer_safety.c, which is SFR-bound and
 * cannot be linked here.  Keep the exact same delegation so the test exercises
 * the same exclusion rule the firmware uses. */
uint8_t out_business_locked(void);

uint8_t safety_idle_refresh_permitted(void)
{
    return (uint8_t)(out_business_locked() == 0);
}

void safety_silence_load(uint8_t ms) { (void)ms; }
uint8_t safety_silence_expired(void) { return 1; }
