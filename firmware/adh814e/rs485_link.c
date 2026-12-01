/*
 * rs485_link.c  --  UART3 (RS485) driver with SOFTWARE direction control
 *
 * HARDWARE  (measured on the real PCB, see board_config.h section 4)
 * ---------------------------------------------------------------------------
 *   MCU : STC8G2K48S4 @ 24 MHz
 *   UART3 @ 9600 8N1 on the default pin mapping:
 *       P0.0 = RXD3 (U3 pin 43), P0.1 = TXD3 (U3 pin 44)
 *   Baud clock: Timer2, 1T mode (S3CON.S3ST3 = 0)
 *       reload = 65536 - FOSC / (4 * baud)
 *              = 65536 - 24 000 000 / 38 400
 *              = 65536 - 625 = 0xFD8F
 *
 *   Transceiver U2 = 3085A.  U2 pin 2 (/RE) and pin 3 (DE) are tied
 *   together on the board (0.3 ohm measured), and that node is driven from
 *   MCU pin 42 = P4.6 through R12 (1k nominal, 983 ohm measured).
 *
 *   => DIRECTION IS DRIVEN BY SOFTWARE ON P4.6.
 *      There is no automatic direction circuit.  The previous firmware
 *      assumed one existed and never toggled DE, which left the driver
 *      permanently disabled (DE measured ~0.01 V) and is exactly why the
 *      RS485 reply never reached the host while the TTL side worked.
 *
 *   Because /RE is tied to DE, the receiver is deaf while we transmit.
 *   That is normal for a half-duplex 3085 node and it also means our own
 *   transmission is never echoed back into the RX buffer.
 *
 * WHY RX IS POLLED, NOT INTERRUPT DRIVEN
 * ---------------------------------------------------------------------------
 *   UART3's interrupt vector number is not identical across the STC8G/STC8H
 *   documentation variants.  A wrong vector number is invisible at compile
 *   time and only shows up as a crash on the first received byte, so this
 *   driver explicitly avoids the risk: Timer0 (vector 1, the classic 8051
 *   assignment) is the ONLY interrupt the firmware uses, and the UART
 *   receiver is serviced from the super-loop.  At 9600 baud a byte lasts
 *   1.04 ms; the main loop turns over in well under 100 us.
 *
 * FRAME DELIMITING
 * ---------------------------------------------------------------------------
 *   Modbus RTU ends a frame with 3.5 character times of silence.  The RX
 *   path loads a millisecond down-counter which the Timer0 ISR decrements;
 *   when it reaches zero the line has been quiet long enough and the frame
 *   is handed to the protocol layer.  (4 ms >= 3.65 ms at 9600 8N1.)
 *
 * TRANSMIT TIMING (this is the part that must not be got wrong)
 * ---------------------------------------------------------------------------
 *   The STC8G datasheet, section 13.4.1 (UART3 control register), says:
 *
 *     "S3TI: Transmit interrupt request flag of UART3.  S3TI is set by the
 *      hardware automatically at the beginning of the stop bit transmittion
 *      and requests interrupt to the CPU."
 *
 *   So when the S3TI of the LAST byte appears, the stop bit has only just
 *   STARTED to shift out; it is still electrically on the wire.  Dropping DE
 *   at that instant truncates the stop bit and the host sees a framing
 *   error on the final character (which typically makes it discard the whole
 *   reply).  The sequence implemented below is therefore:
 *
 *       DE = 1 (drive)  ->  write all bytes  ->  wait S3TI of the last byte
 *       ->  clear S3TI  ->  TAIL DELAY > 1 bit time  ->  DE = 0 (release)
 *
 *   Bit time at 9600 8N1 is 104.17 us, and Modbus allows up to 3.5 character
 *   times (3.65 ms) of silence before the next frame, so the tail delay must
 *   land strictly between those two bounds.  BOARD_RS485_TAIL_OUTER/INNER
 *   are sized for 264 us; see _tx_end() for the cycle count.
 */
#include "rs485_link.h"
#include "modbus_slave.h"
#include "timer_safety.h"

/* ------------------------------------------------------------------ */
/* Baud rate reload                                                   */
/* ------------------------------------------------------------------ */
#define UART3_RELOAD   (65536UL - (BOARD_FOSC_HZ / (4UL * BOARD_UART_BAUD)))
#define UART3_RELOAD_H ((uint8_t)(UART3_RELOAD >> 8))
#define UART3_RELOAD_L ((uint8_t)(UART3_RELOAD & 0xFF))

/* ------------------------------------------------------------------ */
/* Direction control macros (single source of truth for the polarity) */
/* ------------------------------------------------------------------ */
#if BOARD_RS485_DE_ENABLE
#  if BOARD_RS485_DE_ACTIVE
#    define DE_DRIVE()      (BOARD_PIN_RS485_DE = 1)   /* U2 DE=1, /RE=1 -> TX */
#    define DE_RELEASE()    (BOARD_PIN_RS485_DE = 0)   /* U2 DE=0, /RE=0 -> RX */
#  else
#    define DE_DRIVE()      (BOARD_PIN_RS485_DE = 0)
#    define DE_RELEASE()    (BOARD_PIN_RS485_DE = 1)
#  endif
#else
#  define DE_DRIVE()        do { } while (0)
#  define DE_RELEASE()      do { } while (0)
#endif

/* ------------------------------------------------------------------ */
/* State                                                              */
/* ------------------------------------------------------------------ */
static __xdata uint8_t s_rx_buf[BOARD_MODBUS_BUF_SIZE];
static __xdata uint8_t s_frame[BOARD_MODBUS_BUF_SIZE];
static __xdata uint8_t s_reply[BOARD_REPLY_MAX];

static uint8_t  s_rx_len;
static uint8_t  s_rx_overflow;
static uint8_t  s_rx_active;
static uint8_t  s_frame_count;
static uint8_t  s_activity;

/* ------------------------------------------------------------------ */
/* Timing helpers                                                     */
/* ------------------------------------------------------------------ */

/*
 * Bus turnaround delay, used in two places:
 *   - before DE is asserted, so the transceiver's driver does not fight a
 *     slow-releasing remote node on the bus;
 *   - after DE is released, so the receiver has settled before the RX
 *     buffer is flushed.
 * Roughly 40 us: far below one character time, so no inbound byte can be
 * lost, and comfortably above the 3085's driver enable/disable times.
 */
static void _turnaround_delay(void)
{
    volatile uint8_t i;
    for (i = 0; i < 12; i++) {
        __asm nop __endasm;
        __asm nop __endasm;
        __asm nop __endasm;
        __asm nop __endasm;
    }
}

/*
 * Tail delay: guarantees the stop bit of the last byte has fully left the
 * shift register before DE is released.
 *
 * CALIBRATION (24 MHz, 1T core, SDCC --opt-code-speed)
 *   The inner loop body is "nop + increment/compare/store of a volatile
 *   uint8_t" and costs about 10 machine cycles; the outer loop adds ~10 more.
 *   One machine cycle is 41.7 ns at 24 MHz, so one outer iteration is
 *   ~(20 * 10 + 10) * 41.7 ns ~= 8.75 us and the whole delay is
 *   40 * 8.75 us ~= 350 us.
 *
 *   Acceptance window: > 104 us (one bit) and < 3650 us (t3.5).
 *   350 us sits near the geometric middle, so even a 3x error in the cycle
 *   estimate keeps the result inside the window in both directions.
 *   The generated loop was disassembled and its instruction count checked;
 *   see README.md section "RS485 方向控制时序".
 */
static void _tx_end(void)
{
    volatile uint8_t i, j;
    for (i = 0; i < BOARD_RS485_TAIL_OUTER; i++) {
        for (j = 0; j < BOARD_RS485_TAIL_INNER; j++) {
            __asm nop __endasm;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Static helpers                                                     */
/* ------------------------------------------------------------------ */

/* Reading S3BUF does not always clear S3RI on STC8 parts, so do both. */
static void _rx_clear(void)
{
    uint8_t dummy = S3BUF;
    (void)dummy;
    S3CON &= (uint8_t)~S3CON_S3RI;
}

/* Blocking single-byte transmit; returns when S3TI is set, i.e. when the
 * stop bit of that byte has just STARTED.  The caller is responsible for
 * the final tail delay (see _tx_end). */
static void _tx_byte(uint8_t b)
{
    S3BUF = b;
    while (!(S3CON & S3CON_S3TI)) {
        /* wait */
    }
    S3CON &= (uint8_t)~S3CON_S3TI;
}

/* Throw away whatever is sitting in the receiver. */
static void _rx_flush(void)
{
    uint8_t i;
    for (i = 0; i < 3; i++) {
        if (S3CON & S3CON_S3RI)
            _rx_clear();
        else
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Early bus release (called from main() before any other init)       */
/*                                                                    */
/* 8051 port latches reset to 0xFF, so before this write executes     */
/* P4.6 = 1, i.e. U2 DE = 1 and the local node is DRIVING the RS485   */
/* bus with an idle-high level.  Any other node transmitting during   */
/* our start-up would fight that driver.  One write releases it.      */
/*                                                                    */
/* The pin is still quasi-bidirectional here (reset mode).  Writing 0 */
/* turns on its strong pull-down, which sinks the ~1 mA that R12      */
/* feeds into the DE node - far inside the pin's rating.  link_init() */
/* switches the pin to push-pull later; do not reorder the two calls. */
/* ------------------------------------------------------------------ */
void link_early_bus_release(void)
{
    DE_RELEASE();
}

/* ------------------------------------------------------------------ */
/* Flush the transmit/receive state and configure the UART            */
/* ------------------------------------------------------------------ */
void link_init(uint8_t slave_addr)
{
    (void)slave_addr;

    /* ---- 1. Direction pin FIRST, before the UART can drive the bus ----
     *
     * P4.6 settings, in this order:
     *   a) write the latch LOW first so the transceiver is in RECEIVE mode
     *      the moment it becomes an output (no glitch onto the bus);
     *   b) then switch the pin to push-pull (PxM1:PxM0 = 1:0 -> 0:1).
     *
     * P4.6 is not used by any other peripheral in this firmware:
     *   - UART2 alternate mapping (P_SW2.S2_S = 1 -> RxD2 = P4.6) is
     *     explicitly cleared below; UART2 is never enabled;
     *   - P4.6 has no other alternate function on STC8G2K48S4 (see the pin
     *     description table: pin 42 is plain P4.6);
     *   - P4.6 is not P4.6M0/P4.6M1 - those are the mode bits, not the pin.
     */
    BOARD_PIN_RS485_DE = 0;                 /* latch low = receive mode   */
    P4M1 &= (uint8_t)~0x40;                 /* P4.6: M1 = 0               */
    P4M0 |= (uint8_t)0x40;                  /* P4.6: M0 = 1 -> push-pull  */
    DE_RELEASE();

    /* ---- 2. UART3 pin select ----------------------------------------
     * P_SW2.S3_S = 0 -> RxD3/TxD3 on P0.0/P0.1 (what the board wires).
     * P_SW2.S2_S = 0 -> P4.6 is NOT claimed by UART2 as RxD2.
     * EAXFR (P_SW2.7) is left alone: no XFR register is touched.
     */
    P_SW2 &= (uint8_t)~(PSW2_S3_S | PSW2_S2_S);

    /* ---- 3. UART3 port pins -----------------------------------------
     * P0.1 TXD3 : push-pull           (M1 = 0, M0 = 1)
     * P0.0 RXD3 : quasi-bidirectional (M1 = 0, M0 = 0, the reset default)
     * P0.2..P0.5 belong to the 74HC595 chain and are left untouched.    */
    P0M1 &= (uint8_t)~0x03;
    P0M0 = (uint8_t)((P0M0 & (uint8_t)~0x03) | 0x02);

    /* ---- 4. UART3: 8-bit, baud from Timer2, receiver enabled ---- */
    S3CON = S3CON_S3REN;         /* S3SM0 = 0, S3ST3 = 0, S3REN = 1 */

    /* ---- 5. Timer2 as the baud generator: timer mode, 1T, no IRQ ---- */
    AUXR |= AUXR_T2x12;                  /* 1T                        */
    AUXR &= (uint8_t)~AUXR_T2_C_T;       /* timer, not event counter  */
    T2H = UART3_RELOAD_H;
    T2L = UART3_RELOAD_L;
    AUXR |= AUXR_T2R;                    /* start Timer2              */

    s_rx_len = 0;
    s_rx_overflow = 0;
    s_rx_active = 0;
    s_frame_count = 0;
    s_activity = 0;
}

/* ------------------------------------------------------------------ */
uint8_t link_frame_ready(void)
{
    return s_rx_active;
}

uint16_t link_frame_count(void)
{
    return s_frame_count;
}

uint8_t link_activity_seen(void)
{
    return s_activity;
}

/* ------------------------------------------------------------------ */
/* Poll the receiver; one call consumes at most one byte.             */
/* ------------------------------------------------------------------ */
static uint8_t _rx_poll(void)
{
    uint8_t byte;

    if (!(S3CON & S3CON_S3RI))
        return 0;

    byte = S3BUF;
    S3CON &= (uint8_t)~S3CON_S3RI;

    s_activity = 1;

    if (s_rx_len < BOARD_MODBUS_BUF_SIZE) {
        s_rx_buf[s_rx_len++] = byte;
    } else {
        s_rx_overflow = 1;       /* frame longer than the buffer: drop it */
    }

    s_rx_active = 1;
    safety_silence_load(BOARD_MODBUS_GAP_MS);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Snapshot the completed frame and reset the receiver state          */
/* ------------------------------------------------------------------ */
static uint8_t _snapshot_frame(void)
{
    uint8_t n = s_rx_len;
    uint8_t i;

    if (s_rx_overflow)
        n = 0;                   /* over-long frame: silently discard */

    for (i = 0; i < n; i++)
        s_frame[i] = s_rx_buf[i];

    s_rx_len = 0;
    s_rx_overflow = 0;
    s_rx_active = 0;

    return n;
}

/* ------------------------------------------------------------------ */
/* Transmit one complete Modbus reply, with software DE control.      */
/*                                                                    */
/* The whole reply is sent under a single DE assertion.  Releasing DE  */
/* between bytes would be wrong: the 3085 would hand the bus back to   */
/* the receiver in the middle of a frame and the partly driven bus     */
/* would be decoded as garbage by every other node.                    */
/* ------------------------------------------------------------------ */
static void _tx_frame(const uint8_t *buf, uint8_t len)
{
    uint8_t i;

    if (len == 0)
        return;

    /* Let the line settle before we start driving it. */
    _turnaround_delay();

    /* 1) Take the bus.  From here the receiver is deaf by design (/RE=1). */
    DE_DRIVE();

    /* 2) Shift every byte out.  _tx_byte() returns when the stop bit of
     *    that byte has just started, and the next write is latched during
     *    it - the same pacing that already worked over TTL. */
    for (i = 0; i < len; i++)
        _tx_byte(buf[i]);

    /* 3) S3TI of the last byte only marks the START of its stop bit, so
     *    wait out the rest of that bit (plus margin) before releasing. */
    _tx_end();

    /* 4) Release the bus back to the receiver. */
    DE_RELEASE();

    /* 5) Let the transceiver's receiver recover, then drop any glitch it
     *    may have latched while the direction changed. */
    _turnaround_delay();
    _rx_flush();
}

/* ------------------------------------------------------------------ */
void link_poll(void)
{
    uint8_t  n;
    uint8_t  reply_len;

    /* Drain the hardware receiver.  One byte per pass is enough: the loop
     * re-enters long before the next 1.04 ms byte boundary. */
    (void)_rx_poll();

    if (!s_rx_active)
        return;

    /* Wait for the 3.5-character silence that terminates the frame. */
    if (!safety_silence_expired())
        return;

    n = _snapshot_frame();
    if (n == 0)
        return;

    if (s_frame_count != 0xFF)
        s_frame_count++;

    reply_len = modbus_handle(s_frame, n, s_reply);
    if (reply_len == 0)
        return;                  /* broadcast / other address / bad CRC */

    /* Interrupts stay enabled during the transfer: at 9600 baud a 37-byte
     * reply takes ~39 ms, and Timer0 must keep counting so an unlock pulse
     * that is currently running is still cut on time. */
    _tx_frame(s_reply, reply_len);

    s_rx_len = 0;
    s_rx_overflow = 0;
    s_rx_active = 0;
    safety_silence_load(0);
}
