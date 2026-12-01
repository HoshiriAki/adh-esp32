/*
 * main.c  --  ADH814E-V1.0  10x10 electromagnetic-lock matrix cabinet
 *
 * MCU  : STC8G2K48S4  (8051, LQFP48, 48 KB flash, 2 KB xdata SRAM)
 * CLK  : internal 24 MHz IRC   (FOSC = 24 000 000 Hz)
 * BUS  : RS485 / UART3 @ 9600 8N1, Modbus RTU slave, address 0x01
 *
 * POWER-ON SEQUENCE (deliberately in this order)
 *   1. /OE is forced to its DISABLING level as the very first statement of
 *      main(), before any variable is examined and before any function call.
 *      On STC8G all port latches reset to 1, so P0.3 (=/OE) is already high
 *      at reset; this write makes the intent explicit and survives a change
 *      of the pin's reset state.
 *      The RS485 direction pin P4.6 is released (driven low = receive) in
 *      the same step, because it also resets HIGH and would otherwise keep
 *      the local 3085 driver enabled during the whole start-up.
 *   2. The 24-bit chain is cleared, latched, and the safe state is verified
 *      BEFORE any other peripheral is touched.
 *   3. Timer0 (the 1 ms pulse limiter) is started.
 *   4. UART3 direction pin / UART3 / LEDs / slave address are brought up.
 *   5. The hardware watchdog is started last, so the (slow) power-on
 *      initialisation cannot trip it.
 */
#include "board_config.h"
#include "hc595_matrix.h"
#include "timer_safety.h"
#include "matrix_map.h"
#include "rs485_link.h"
#include "modbus_slave.h"
#include "board_io.h"
#include "profile.h"
#include "output_engine.h"
#include "raw24.h"

/* ------------------------------------------------------------------ */
/* The one and only interrupt handler.                                */
/*                                                                    */
/* SDCC emits the 8051 vector table only into the translation unit    */
/* containing main(); an __interrupt function in another module would */
/* compile but its vector is silently dropped.  The Timer0 vector is  */
/* therefore declared here and the bodies live in timer_safety.c and  */
/* raw24.c.  Order matters only in that both must run every tick:     */
/* safety_timer_tick() owns the unlock pulse, raw24_tick() owns the    */
/* diagnostic hold, and neither may be skipped.                        */
/* ------------------------------------------------------------------ */
void timer0_isr(void) __interrupt(IRQ_TIMER0)
{
    safety_timer_tick();
    raw24_tick();
}

/* ------------------------------------------------------------------ */
/* Fallback for a board whose mapping table is inconsistent.          */
/* Never energise anything; blink both LEDs to signal a config error. */
/* ------------------------------------------------------------------ */
static void _config_error_hang(void)
{
    uint16_t i;
    uint8_t  phase = 0;

    io_init();

    for (;;) {
        hc595_force_off(0x000000UL);  /* stay in / keep returning to OFF */
        io_set_led1(phase);
        io_set_led2(phase);

        /* ~250 ms busy wait.  The watchdog is not armed yet, so this loop
         * relies on the periodic hc595_force_off() above: the outputs can
         * never stay energised even if the loop is disturbed. */
        for (i = 0; i < 60000U; i++) {
            /* spin */
        }
        phase = (uint8_t)!phase;
    }
}

/* ------------------------------------------------------------------ */
int main(void)
{
    uint8_t addr;

    /* ==================================================================
     * STEP 1 -- physical safety, before anything else.
     * ================================================================== */
    HC595_OE_DISABLE();

    /* The STC8G resets every port latch to 1, so P4.6 (= U2 DE//RE) is HIGH
     * out of reset and the local RS485 node would be driving the bus during
     * the whole start-up sequence.  Release it immediately, before any other
     * initialisation can take time. */
    link_early_bus_release();

    /* ==================================================================
     * STEP 2 -- configure the output pins, clear and latch the chain.
     * ================================================================== */
    hc595_init_off();

    /* The legacy 10x10 table must be self-consistent; otherwise refuse to run
     * unlocks at all.  (A broken table could energise two rows at once.) */
    if (!matrix_map_is_valid()) {
        _config_error_hang();
    }

    /* Bring up the addressing layer.  profile_init() selects
     * PROFILE_DEFAULT_ID (LEGACY_10X10), which reproduces the v1.0.1
     * behaviour exactly, and resets the CUSTOM table and the per-channel
     * polarity table to their compiled-in defaults. */
    profile_init();

    /* RAW24 starts out NOT holding: after a reset the chain must be idle,
     * never carrying a diagnostic word across a power cycle. */
    raw24_init();

    /* Tell the safety layer which word "all off" means for the polarity table
     * that is now in force.  The reset default happens to be 0x000000, but
     * making it explicit keeps the two modules from drifting apart. */
    safety_set_idle_pattern(out_idle_pattern());
    hc595_force_off(safety_idle_pattern());

    /* With the default profile the two independent mapping stacks (legacy
     * 10x10 and the profile engine) must agree.  If they ever diverge the
     * board would answer CMD_CELL differently depending on which path built
     * the pattern, so refuse to run instead. */
    if (!profile_is_valid()) {
        _config_error_hang();
    }

    /* ==================================================================
     * STEP 3 -- 1 ms tick / pulse limiter.
     * ================================================================== */
    safety_init();

    /* ==================================================================
     * STEP 4 -- I/O and communication.
     * ================================================================== */
    io_init();

    addr = io_read_address();
    if (addr < 0x01 || addr > 0x10)
        addr = 0x01;

    modbus_init(addr);
    link_init(addr);

    /* ==================================================================
     * STEP 5 -- hardware watchdog: once started it cannot be stopped.
     * ================================================================== */
    safety_wdt_start();

    /* ==================================================================
     * STEP 6 -- super-loop.  Every iteration must complete for the
     *           watchdog to be fed.
     * ================================================================== */
    for (;;) {
        /* a) Watchdog: only a healthy iteration reaches this point. */
        safety_wdt_feed();

        /* b) RS485: receive bytes, delimit frames, validate and answer. */
        link_poll();

        /* c) Safety supervisor: finish any deferred cut, keep the chain
         *    at the OFF word while idle. */
        safety_service();

        /* d) Status LEDs. */
        io_update_leds();
    }
}
