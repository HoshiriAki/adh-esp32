/*
 * board_io.c  --  DIP switch, status LEDs
 *
 * Both are optional and compiled out by default because neither the DIP
 * switch nor the LEDs have been measured on this board yet.  See
 * board_config.h section 6 and 7, and PINOUT_TODO.md.
 */
#include "board_io.h"
#include "timer_safety.h"

/* ------------------------------------------------------------------ */
/* LED helpers                                                        */
/* ------------------------------------------------------------------ */
#if BOARD_LED_ENABLE
#  if BOARD_LED_ACTIVE_LOW
#    define LED_ON(pin)    ((pin) = 0)
#    define LED_OFF(pin)   ((pin) = 1)
#  else
#    define LED_ON(pin)    ((pin) = 1)
#    define LED_OFF(pin)   ((pin) = 0)
#  endif
#endif

void io_set_led1(uint8_t on)
{
#if BOARD_LED_ENABLE
    if (on)
        LED_ON(BOARD_PIN_LED_1);
    else
        LED_OFF(BOARD_PIN_LED_1);
#else
    (void)on;
#endif
}

void io_set_led2(uint8_t on)
{
#if BOARD_LED_ENABLE
    if (on)
        LED_ON(BOARD_PIN_LED_2);
    else
        LED_OFF(BOARD_PIN_LED_2);
#else
    (void)on;
#endif
}

/* ------------------------------------------------------------------ */
void io_init(void)
{
#if BOARD_LED_ENABLE
    /* LEDs: push-pull outputs, driven off first. */
    LED_OFF(BOARD_PIN_LED_1);
    LED_OFF(BOARD_PIN_LED_2);
    P2M1 &= (uint8_t)~0x03;
    P2M0 |= (uint8_t)0x03;
#endif

#if BOARD_ADDR_USE_DIP
    /* DIP switch inputs: high-impedance digital input.
     * PxM1:PxM0 = 10 -> input only (external pull-ups assumed). */
    P1M1 |= (uint8_t)0x0F;
    P1M0 &= (uint8_t)~0x0F;
#endif
}

/* ------------------------------------------------------------------ */
uint8_t io_read_address(void)
{
#if BOARD_ADDR_USE_DIP
    uint8_t a, b;
    uint32_t t0;

    /* Sample twice a couple of milliseconds apart to reject contact bounce
     * at power-up. */
    a = (uint8_t)(P1 & 0x0F);
    t0 = safety_millis();
    while ((uint32_t)(safety_millis() - t0) < 3U) {
        /* settle */
    }
    b = (uint8_t)(P1 & 0x0F);
    a = (uint8_t)(a & b);

#if BOARD_DIP_ACTIVE_LOW
    a = (uint8_t)(~a & 0x0F);
#endif

    /* S1 = 0000 is mapped to address 0x01. */
    if (a == 0x00 && BOARD_ADDR_DIP_ALL_ZERO_IS_1)
        return 0x01;

    /* Legal range is 0x01..0x10; the 4-bit switch tops out at 0x0F. */
    if (a > 0x10)
        return 0x01;

    return a;
#else
    return (uint8_t)BOARD_ADDR_FIXED;
#endif
}

/* ------------------------------------------------------------------ */
void io_update_leds(void)
{
#if BOARD_LED_ENABLE
    static uint32_t s_hb_ms;
    static uint8_t  s_hb_state;
    lock_state_t    st = safety_state();
    uint32_t        now = safety_millis();

    if (st == LOCK_STATE_IDLE) {
        /* heartbeat: LED1 blinks, LED2 off */
        if ((uint32_t)(now - s_hb_ms) >= BOARD_LED_HEARTBEAT_MS) {
            s_hb_ms = now;
            s_hb_state = (uint8_t)!s_hb_state;
        }
        io_set_led1(s_hb_state);
        io_set_led2(0);
    } else if (st == LOCK_STATE_UNLOCKING) {
        io_set_led1(1);
        io_set_led2(1);
    } else {
        /* cooling: 100 ms blink */
        uint8_t phase = (uint8_t)((now / 100UL) & 0x01);
        io_set_led1(phase);
        io_set_led2(phase);
    }
#endif
}
