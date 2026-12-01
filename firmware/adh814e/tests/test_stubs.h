/*
 * test_stubs.h  --  fake hardware + safety API used by the host unit tests
 *
 * The real timer_safety.c and hc595_matrix.c are SFR-bound and cannot be
 * linked on a PC, so the tests supply stand-ins that keep exactly the
 * observable behaviour the protocol and RAW24 layers rely on, and record what
 * they were asked to do.
 */
#ifndef TEST_STUBS_H
#define TEST_STUBS_H

#include <stdint.h>
#include "timer_safety.h"

void    stubs_reset(void);
void    stubs_set_state(lock_state_t s);

uint32_t stubs_last_pattern(void);
uint16_t stubs_last_pulse(void);
uint8_t  stubs_state(void);
uint8_t  stubs_estop_calls(void);

/* ---- observable 74HC595 chain state ---- */
uint32_t stubs_chain_word(void);     /* last word latched                */
uint8_t  stubs_chain_oe_off(void);   /* 1 = outputs disabled right now   */
uint32_t stubs_write_count(void);    /* number of latch/write operations */

#endif /* TEST_STUBS_H */
