/*
 * timer_safety.c  --  Timer0 1 ms tick, unlock pulse limiter, watchdog
 *
 * TIMER0 SETUP (STC8G, FOSC = 24 MHz)
 * -------------------------------------------------------------------------
 *  AUXR.T0x12 = 1        -> Timer0 counts at FOSC (1T), not FOSC/12.
 *  TMOD[1:0]  = 00       -> on STC8 mode 0 is "16-bit auto-reload from
 *                           [TH0,TL0]" (NOT the classic 8051 13-bit mode).
 *  reload     = 65536 - FOSC/1000 = 65536 - 24000 = 0xA240
 *  => overflow every 1.000 ms.
 *
 * WHERE THE PULSE IS CUT
 * -------------------------------------------------------------------------
 *  The pulse is counted down ONLY by the Timer0 ISR.  When the counter hits
 *  zero the ISR drives /OE to its disabling level in its first instruction
 *  (the outputs die immediately), then shifts and latches 24 zeros and
 *  re-enables /OE, so the chain actively holds every ULN2003A input low.
 *  The bit-banging is inlined into the ISR; no function is called, so the
 *  cut can never be delayed or re-entered.
 *
 *  The main loop cannot extend a pulse: it has no write access to
 *  s_pulse_remaining once s_state == LOCK_STATE_UNLOCKING, and it runs with
 *  interrupts masked while it touches the chain.
 *
 * ATOMICITY
 * -------------------------------------------------------------------------
 *  All chain writes run with EA cleared, so Timer0 can never observe a
 *  half-shifted word.
 */
#include "timer_safety.h"
#include "hc595_matrix.h"
#include "matrix_map.h"

/* Declared here rather than pulled in via raw24.h: this module only needs the
 * one predicate, and keeping the dependency narrow makes the layering obvious
 * (safety does not own the RAW24 state, it just asks whether refreshing is
 * allowed right now). */
uint8_t out_business_locked(void);

/* ------------------------------------------------------------------ */
uint8_t safety_idle_refresh_permitted(void)
{
    return (uint8_t)(out_business_locked() == 0);
}

/* ------------------------------------------------------------------ */
/* Critical section helpers                                           */
/* ------------------------------------------------------------------ */
#define IRQ_SAVE()      (EA)
#define IRQ_OFF()       (EA = 0)
#define IRQ_RESTORE(x)  (EA = (x))

/* ------------------------------------------------------------------ */
/* Timer0 reload value                                                */
/* ------------------------------------------------------------------ */
#define T0_RELOAD   (65536UL - (BOARD_FOSC_HZ / BOARD_TIMER0_TICK_HZ))
#define T0_RELOAD_H ((uint8_t)(T0_RELOAD >> 8))
#define T0_RELOAD_L ((uint8_t)(T0_RELOAD & 0xFF))

/* ------------------------------------------------------------------ */
/* State machine                                                      */
/*                                                                    */
/* All of it lives in the internal 2 KB xdata, not in DSEG: the 8051's */
/* directly addressable RAM is only ~116 bytes on this part and the    */
/* stack needs most of it.  At 24 MHz a MOVX access costs two machine  */
/* cycles, which is irrelevant for a 1 ms tick.                        */
/* ------------------------------------------------------------------ */
static volatile __xdata lock_state_t s_state;
static volatile __xdata uint16_t     s_pulse_remaining;
static volatile __xdata uint16_t     s_cool_remaining;

static volatile __xdata uint32_t s_tick_ms;       /* free running     */

static __xdata uint8_t  s_last_result;
static __xdata uint8_t  s_wdt_reset_seen;
static __xdata uint32_t s_idle_refresh_ms;

/* Idle word mirrored for the ISR.  Defaults to 0 (the active-high board),
 * and is updated by safety_set_idle_pattern() whenever the polarity table
 * changes.  Declared volatile because the ISR reads it. */
static volatile __xdata uint32_t s_idle_pattern;

/* ------------------------------------------------------------------ */
/* Inter-frame silence counter (ISR driven)                           */
/* ------------------------------------------------------------------ */
static volatile __xdata uint8_t s_silence_ms;

void safety_silence_load(uint8_t ms)
{
    s_silence_ms = ms;
}

uint8_t safety_silence_expired(void)
{
    return (uint8_t)(s_silence_ms == 0);
}

/* ------------------------------------------------------------------ */
/* 1 ms tick body.                                                     */
/*                                                                     */
/* NOTE: the Timer0 interrupt *wrapper* lives in main.c.  SDCC only    */
/* emits the 8051 interrupt vector table into the translation unit     */
/* that contains main(); an __interrupt function placed in another     */
/* module compiles fine but its vector is silently omitted, so the     */
/* interrupt would never fire.  Keeping the one and only ISR next to   */
/* main() makes that impossible to get wrong.                          */
/* ------------------------------------------------------------------ */
void safety_timer_tick(void)
{
    s_tick_ms++;

    if (s_silence_ms != 0)
        s_silence_ms--;

    switch (s_state) {
    case LOCK_STATE_UNLOCKING:
        if (s_pulse_remaining != 0)
            s_pulse_remaining--;
        if (s_pulse_remaining == 0) {
            uint8_t i;

            /* ==========================================================
             * HARD CUT.  Runs inside the Timer0 ISR, so the main loop has
             * no way to stretch the pulse.
             *
             * 1) /OE is driven to the disabling level in the very first
             *    instruction -- the outputs go dead immediately even if
             *    the rest of this block were somehow delayed.
             * 2) The 24 idle-level bits are then shifted and latched, and
             *    /OE is re-enabled, so the chain actively holds every
             *    ULN2003A input at its own idle level instead of leaving it
             *    floating.
             *
             * WHY THE IDLE WORD IS NOT HARD-CODED TO ZERO
             *    "All zero" only means "all off" while every channel is
             *    active-high.  The polarity table is runtime configurable
             *    (CMD_POLARITY), and a channel configured active-low idles
             *    HIGH -- latching zeros into it would switch it ON at the
             *    exact moment the firmware is trying to cut the pulse.
             *    The idle word is therefore mirrored into an ISR-visible
             *    shadow by safety_set_idle_pattern(), which runs in the main
             *    context whenever the polarity table changes.
             *
             * The bit-banging is inlined (no function call) so that this
             * path can never be re-entered from another context.  No RAM is
             * touched while shifting, so a corrupted stack cannot produce a
             * partially-driven chain.
             * ========================================================== */
            HC595_OE_DISABLE();
            HC595_SER_LOW();
            HC595_SRCLK_LOW();
            HC595_RCLK_LOW();

            for (i = 0; i < BOARD_595_BIT_COUNT; i++) {
                /* MSB first, matching hc595_write().  s_idle_pattern is
                 * __xdata, read once per bit through MOVX; that is 2 machine
                 * cycles and irrelevant inside a 1 ms tick. */
                if (s_idle_pattern & ((uint32_t)1UL << (BOARD_595_BIT_COUNT - 1 - i)))
                    HC595_SER_HIGH();
                else
                    HC595_SER_LOW();
                HC595_SRCLK_HIGH();
                __asm nop __endasm;
                HC595_SRCLK_LOW();
            }

            HC595_RCLK_HIGH();
            __asm nop __endasm;
            HC595_RCLK_LOW();

#if BOARD_595_OE_IDLE_ACTIVE
            HC595_OE_ENABLE();
#endif

            s_state = LOCK_STATE_COOLING;
            s_cool_remaining = BOARD_COOLDOWN_MS;
        }
        break;

    case LOCK_STATE_COOLING:
        if (s_cool_remaining != 0)
            s_cool_remaining--;
        if (s_cool_remaining == 0)
            s_state = LOCK_STATE_IDLE;
        break;

    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Watchdog                                                           */
/* ------------------------------------------------------------------ */
/*
 * WDT_CONTR layout:  [7] FLAG  [6] -  [5] EN  [4] CLR  [3] IDL  [2:0] PS
 * Overflow period = 12 * 32768 * 2^(PS+1) / FOSC
 *   PS = 7  ->  ~4.19 s @ 24 MHz   (plenty for one main-loop iteration,
 *                                   short enough to recover quickly)
 */
#define WDT_REG_VALUE()  (uint8_t)(0x20 | 0x10 | (BOARD_WDT_PRESCALER & 0x07))

void safety_wdt_start(void)
{
    WDT_CONTR = WDT_REG_VALUE();   /* EN = 1, CLR = 1, PS = configured */
}

void safety_wdt_feed(void)
{
#if BOARD_WDT_FEED_IN_LOOP
    WDT_CONTR = WDT_REG_VALUE();
#endif
}

/* ------------------------------------------------------------------ */
void safety_init(void)
{
    uint8_t wdt;

    /* Read the watchdog register BEFORE writing anything: bit 7 is the
     * overflow flag, which survives a WDT reset and is only cleared by
     * software or a power-on reset.  The same read also tells us whether the
     * WDT is still running from before the reset (on STC8 the WDT cannot be
     * stopped once started, and WDT_CONTR is not reset by a watchdog reset).
     * The register is therefore reprogrammed with the final prescaler value
     * immediately -- writing 0 here would select the shortest prescaler and
     * could reset the chip again in the middle of initialisation. */
    wdt = WDT_CONTR;
    s_wdt_reset_seen = (uint8_t)((wdt & 0x80) ? 1 : 0);

    /* Clear the flag, reload the counter and set the long prescaler. */
    WDT_CONTR = WDT_REG_VALUE();

    /* ---- Timer0: 1T, 16-bit auto-reload, 1 ms ---- */
    AUXR |= 0x80;                  /* T0x12 = 1 -> 1T                     */
    TMOD &= (uint8_t)0xFC;         /* TMOD[1:0] = 00                      */
    TH0 = T0_RELOAD_H;
    TL0 = T0_RELOAD_L;

    PT0 = 1;                       /* pulse cut has the highest priority  */
    ET0 = 1;

    s_state = LOCK_STATE_IDLE;
    s_pulse_remaining = 0;
    s_cool_remaining = 0;
    s_tick_ms = 0;
    s_silence_ms = 0;
    s_last_result = LOCK_RES_NONE;
    s_idle_refresh_ms = 0;
    s_idle_pattern = 0x000000UL;

    TR0 = 1;

    /* Global interrupts on: from this moment the pulse limiter is armed and
     * can cut the outputs no matter what the rest of the initialisation
     * does.  (The chain itself is already in the OFF state.) */
    EA = 1;
}

/* ------------------------------------------------------------------ */
uint32_t safety_millis(void)
{
    uint8_t saved = IRQ_SAVE();
    uint32_t v;
    IRQ_OFF();
    v = s_tick_ms;
    IRQ_RESTORE(saved);
    return v;
}

/* ------------------------------------------------------------------ */
uint8_t safety_request_unlock(uint32_t pattern, uint16_t pulse_ms)
{
    uint8_t saved;

    if (pulse_ms < BOARD_PULSE_MIN_MS || pulse_ms > BOARD_PULSE_MAX_MS) {
        s_last_result = LOCK_RES_PULSE;
        return LOCK_RES_PULSE;
    }
    /* A request that is identical to the idle word would energise nothing.
     * Compare against the LIVE idle word, not against a literal zero: with a
     * mixed-polarity table the idle word is not zero and "== 0" would let a
     * no-op request report success. */
    if (pattern == s_idle_pattern) {
        s_last_result = LOCK_RES_RANGE;
        return LOCK_RES_RANGE;
    }

    saved = IRQ_SAVE();
    IRQ_OFF();

    if (s_state != LOCK_STATE_IDLE) {
        IRQ_RESTORE(saved);
        s_last_result = LOCK_RES_BUSY;
        return LOCK_RES_BUSY;
    }

    /* Arm the countdown BEFORE energising so the very first tick already
     * counts against the pulse, then drive the chain. */
    s_pulse_remaining = pulse_ms;
    s_state = LOCK_STATE_UNLOCKING;

    hc595_write(pattern);          /* EA is already clear -> atomic */

    IRQ_RESTORE(saved);

    s_last_result = LOCK_RES_OK;
    return LOCK_RES_OK;
}

/* ------------------------------------------------------------------ */
void safety_emergency_off(void)
{
    uint8_t saved = IRQ_SAVE();
    IRQ_OFF();

    HC595_OE_DISABLE();            /* instant cut, before anything else */
    hc595_force_off(s_idle_pattern);

    s_state = LOCK_STATE_IDLE;
    s_pulse_remaining = 0;
    s_cool_remaining = 0;

    IRQ_RESTORE(saved);

    s_last_result = LOCK_RES_OK;
}

/* ------------------------------------------------------------------ */
void safety_set_idle_pattern(uint32_t pattern)
{
    uint8_t saved = IRQ_SAVE();
    IRQ_OFF();
    s_idle_pattern = pattern & 0x00FFFFFFUL;
    IRQ_RESTORE(saved);
}

uint32_t safety_idle_pattern(void)
{
    return s_idle_pattern;
}

/* ------------------------------------------------------------------ */
lock_state_t safety_state(void)
{
    return s_state;
}

uint16_t safety_remaining_ms(void)
{
    uint8_t saved = IRQ_SAVE();
    uint16_t v;
    IRQ_OFF();
    if (s_state == LOCK_STATE_UNLOCKING)
        v = s_pulse_remaining;
    else if (s_state == LOCK_STATE_COOLING)
        v = s_cool_remaining;
    else
        v = 0;
    IRQ_RESTORE(saved);
    return v;
}

/* ------------------------------------------------------------------ */
void safety_service(void)
{
    uint32_t now;

    now = safety_millis();

    /* While idle, re-latch the OFF word periodically.  ESD or a supply
     * glitch can flip bits in the chain; with /OE active this refresh is
     * what keeps the locks provably de-energised.
     *
     * The refresh MUST NOT run while a RAW24 diagnostic word is held: it
     * would overwrite the host's mask with the idle word every 500 ms and
     * silently turn a requested pattern into a different one mid-measurement.
     * hc595_force_off() called from raw24_release() and from the Timer0 cut
     * still restores the idle word the moment the hold ends. */
    if (s_state == LOCK_STATE_IDLE && safety_idle_refresh_permitted()) {
        if ((uint32_t)(now - s_idle_refresh_ms) >= BOARD_IDLE_REFRESH_MS) {
            uint8_t saved = IRQ_SAVE();
            IRQ_OFF();
            s_idle_refresh_ms = now;
            hc595_force_off(s_idle_pattern);
            IRQ_RESTORE(saved);
        }
    }
}

/* ------------------------------------------------------------------ */
uint8_t safety_last_result(void)
{
    return s_last_result;
}

void safety_set_result(uint8_t r)
{
    s_last_result = r;
}

uint8_t safety_wdt_reset_seen(void)
{
    return s_wdt_reset_seen;
}
