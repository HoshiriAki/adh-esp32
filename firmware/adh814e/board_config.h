/*
 * board_config.h  --  ADH814E-V1.0  (STC8G2K48S4, LQFP48)
 *                     10 x 10 electromagnetic-lock matrix cabinet controller
 *
 * ============================================================================
 *  THIS IS THE ONLY FILE THAT NEEDS TO BE EDITED TO PORT TO ANOTHER BOARD.
 *  Every pin, polarity, bit mapping, timing constant and protocol default of
 *  the firmware is collected here.
 * ============================================================================
 *
 *  MEASURED / CONFIRMED  (multimeter + continuity, 2026-11-28)
 *  ---------------------------------------------------------------
 *  MCU            : STC8G2K48S4, LQFP48
 *  Clock          : internal 24 MHz IRC  (FOSC = 24 000 000 Hz)
 *  74HC595 chain  : 3 x 74HC595 = 24 outputs, bit-banged, MSB first
 *      U8 pin 11 (SRCLK) -> MCU pin 48 -> P5.2
 *      U8 pin 12 (RCLK)  -> MCU pin 47 -> P0.4
 *      U8 pin 13 (OE)    -> MCU pin 46 -> P0.3   (active LOW)
 *      U8 pin 14 (SER)   -> MCU pin 45 -> P0.2
 *      (pin 48 is P5.2 on LQFP48, not P0.5 - see section 3 below)
 *  RS485          : UART3, 9600 8N1, U2 = 3085A, SOFTWARE direction on P4.6
 *      TXD3 -> MCU pin 44 -> P0.1
 *      RXD3 -> MCU pin 43 -> P0.0
 *      (UART3 default pin mapping; P_SW2 pin-switch bit left at reset value)
 *  Drive polarity : shift-register bit 0 -> 0 = OFF / 1 = ON (via ULN2003A)
 *
 *  NOT YET MEASURED  (safe defaults - verify, then adjust here)
 *  ---------------------------------------------------------------
 *  DIP switch S1   : P1.0..P1.3 assumed.  Slave address is hard-coded to 0x01
 *                    until S1 is measured; set BOARD_ADDR_USE_DIP to 1 then.
 *  Status LEDs     : P2.0 / P2.1 assumed.
 *  24-bit -> row/col bit assignment: default "rows = bits 0..9, columns =
 *                    bits 10..19".  Use the jog command (see PROTOCOL.md) to
 *                    calibrate, then correct BOARD_ROW_BIT_LIST /
 *                    BOARD_COL_BIT_LIST below.
 *
 *  Everything in this file is plain C and is also consumed by the host unit
 *  tests, therefore it must never reference SFRs directly except through the
 *  BOARD_TARGET guard at the bottom.
 */
#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

/* ==========================================================================
 * 0. Build / target switch
 * ========================================================================== */
#ifndef BOARD_HOST_TEST
#define BOARD_HOST_TEST 0
#endif

/* ==========================================================================
 * 1. Clock
 * ========================================================================== */
#define BOARD_FOSC_HZ           24000000UL   /* internal 24 MHz IRC          */
#define BOARD_FOSC_MHZ          24

/* ==========================================================================
 * 2. Watchdog
 *    WDT_CONTR prescaler field PS = 0..7, overflow ~=
 *        12 * 32768 * 2^(PS+1) / FOSC
 *    PS = 7  ->  256 prescale  ->  ~4.19 s @ 24 MHz
 * ========================================================================== */
#define BOARD_WDT_PRESCALER     7            /* 2^(7+1) = 256                */
#define BOARD_WDT_FEED_IN_LOOP  1

/* ==========================================================================
 * 3. 74HC595 chain  (3 devices, 24 outputs)
 * --------------------------------------------------------------------------
 * One logical 24-bit word is shifted out MSB first:
 *   bit23 is shifted first, bit0 is shifted last.
 * Therefore bit0 ends up in the LAST device of the chain (the one closest
 * to the MCU on the Q7' daisy chain) -- see PINOUT_TODO.md.
 * ========================================================================== */
#define BOARD_595_BIT_COUNT     24

/* ---- pins: physical pin number of U3 (STC8G2K48S4 LQFP48) in bracket ----
 *
 * VERIFIED against the STC8G series manual, section 2.4.2 "Pinouts" and the
 * LQFP48 pin-description table:
 *      pin 43 = P0.0 (RxD3)     pin 46 = P0.3
 *      pin 44 = P0.1 (TxD3)     pin 47 = P0.4
 *      pin 45 = P0.2            pin 48 = P5.2   <-- NOT P0.5
 * On LQFP48, P0.5 is on pin 2, not pin 48.  The 74HC595 SRCLK was measured
 * on MCU pin 48, therefore it is driven by P5.2.  This is the single most
 * important correction over the "pins 43..48 = P0.0..P0.5" assumption.
 */
#define BOARD_PIN_595_SER       P02          /* pin 45  (U8 pin 14, SER)     */
#define BOARD_PIN_595_SRCLK     P52          /* pin 48  (U8 pin 11, SRCLK)   */
#define BOARD_PIN_595_RCLK      P04          /* pin 47  (U8 pin 12, RCLK)    */
#define BOARD_PIN_595_OE        P03          /* pin 46  (U8 pin 13, /OE)     */

#define BOARD_595_HAS_OE        1            /* 1 = /OE pin is wired         */
#define BOARD_595_OE_ACTIVE_LOW 1            /* 1 = pull LOW to enable outputs */

/* --------------------------------------------------------------------------
 * 3.1 SAFE-OFF pattern
 *     Writing 0x000000 drives every 74HC595 output LOW, which drives every
 *     ULN2003A input LOW and leaves its open-collector outputs high-Z.
 *
 *     NOTE: what the MOS gate nodes do in that state is NOT established.
 *     Measured on the real board: with the 595 outputs at 0, the N-MOS gate
 *     sat at VGS ~= 2.13 V (idle) and dropped to ~0.64 V when a bit was
 *     driven HIGH.  The gate bias network (RP14) topology is UNKNOWN, so
 *     "0x000000 == all MOSFETs physically off" is an ASSUMPTION, not a
 *     verified fact.  See docs/FIRMWARE_REVIEW.md section 2.
 *
 *     Do NOT change this constant before the polarity is measured.  The
 *     firmware keeps the well-tested behaviour of the shipped release.
 * -------------------------------------------------------------------------- */
#define BOARD_595_OFF_PATTERN   0x000000UL

/* --------------------------------------------------------------------------
 * 3.2 Row / column drive polarity.
 *     1 = the shift-register bit must be 1 to energise the winding.
 *     0 = the shift-register bit must be 0 to energise the winding
 *         (in that case BOARD_595_OFF_PATTERN must be adjusted accordingly).
 *
 *     UNVERIFIED.  The only hardware evidence so far (bit 10) shows the
 *     N-MOS gate voltage DROPPING when the bit is driven high, i.e. the
 *     effective polarity for that one channel looks inverted relative to
 *     this default.  One channel on one device family is not enough to
 *     change the constant; measure before editing.
 * -------------------------------------------------------------------------- */
#define ROW_ACTIVE_LEVEL        1
#define COL_ACTIVE_LEVEL        1

/* --------------------------------------------------------------------------
 * 3.3 24-bit  ->  (row 1..10, column 1..10)  mapping table.
 *     Entry n (0-based) is the shift-register bit number driven by
 *     row (n+1) / column (n+1).  Unused / spare outputs must not appear.
 *
 *     DEFAULT (un-calibrated):
 *        rows    = bits  0 ..  9
 *        columns = bits 10 .. 19
 *        bits 20..23 spare (always programmed to the OFF level)
 *
 *     After calibrating with the jog command, just rewrite these two lists.
 * -------------------------------------------------------------------------- */
#define BOARD_ROW_BIT_LIST  { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 }
#define BOARD_COL_BIT_LIST  { 10, 11, 12, 13, 14, 15, 16, 17, 18, 19 }

#define BOARD_ROWS          10
#define BOARD_COLS          10
#define BOARD_CELL_COUNT    (BOARD_ROWS * BOARD_COLS)   /* 100 */

/* --------------------------------------------------------------------------
 * 3.4 ACTUAL CABINET (measured at the cabinet, E04, 2026-11-30)
 *
 *     The cabinet really installed at the site is NOT the 10x10 matrix above.
 *     E04 records, as USER_CONFIRMED:
 *       - 40 locks total;
 *       - physical layout 10 rows x 4 columns;
 *       - two white harness connectors (8-pin and 5-pin) carrying 13 wires;
 *       - 8 x 5 = 40, i.e. the harness is COMPATIBLE with a 40-intersection
 *         matrix but the full mapping is NOT verified.
 *
 *     The 10x10 board assumption (BOARD_ROWS/BOARD_COLS, section 3.3) is kept
 *     untouched: it is the behaviour the shipped v1.0.1 release exposes on
 *     CMD_CELL/CMD_ROWCOL and the profile P01 LEGACY_10X10 preserves it.
 *     These cabinet constants only describe the PHYSICAL cabinet and are
 *     used by the cabinet profiles (P02/P03/P04) and by the host tool.
 *
 *     Do not "unify" the two numbers.  Which one the board actually drives,
 *     and how the 8x5 harness relates to the 10x10 board assumption, is an
 *     open research question (E04 section 5).
 * -------------------------------------------------------------------------- */
#define BOARD_CABINET_ROWS      10
#define BOARD_CABINET_COLS      4
#define BOARD_CABINET_CELLS     (BOARD_CABINET_ROWS * BOARD_CABINET_COLS)  /* 40 */

/* Harness capacity, from E04 photo observation of the two white connectors.
 * These are WIRE COUNTS, not confirmed manufacturer pin numbers. */
#define BOARD_HARNESS_8PIN_LINES    8
#define BOARD_HARNESS_5PIN_LINES    5

/* --------------------------------------------------------------------------
 * 3.5 Driver polarity table (per 74HC595 bit), UNVERIFIED except where noted.
 *
 *   MEASURED (E01, bit 10 only):
 *     bit10 = 1  ->  U9 pin 2 (QC) = 4.95 V
 *                 ->  U13 IN4    = 4.9 V
 *                 ->  U13 OUT4   = 2.14 V idle falling to 0.86 V
 *                 ->  Q9 G1 VGS  = 2.13 V idle falling to 0.64 V
 *     i.e. for THIS ONE N-MOS channel a HIGH shift-register bit drives the
 *     gate DOWN, which is the direction that turns an N-MOS OFF.
 *
 *   Everything below is therefore the un-measured default (active = 1) and
 *   MUST NOT be reported as a verified polarity.  driver_map.c tracks this
 *   separately in its BOARD_DRV_* tables so a later measurement only edits
 *   data.
 * -------------------------------------------------------------------------- */
#define BOARD_DRV_POLARITY_KNOWN_MASK   0x000400UL   /* bit 10 only */

/* ==========================================================================
 * 4. RS485 / UART3   (U2 = 3085A, SOFTWARE direction control)
 * --------------------------------------------------------------------------
 * MEASURED ON THE REAL PCB (2026-11-29, multimeter + logic probe)
 * --------------------------------------------------------------------------
 *   U2 pin 2 (/RE) and pin 3 (DE) are hard-tied together: 0.3 ohm.
 *   The /RE+DE node is driven from MCU pin 42 = P4.6 through R12 (1k
 *   nominal); measured 983 ohm between P4.6 and U2 DE.
 *   U2 VCC = 5 V, U2 DI idles at 5 V (TXD3 idle-high) - healthy.
 *   With the original firmware the DE pin measured ~0.01 V permanently,
 *   including during "transmission": the driver was never enabled, so no
 *   byte ever left the RS485 side.  UART3 TTL on J12 TX3 worked, which
 *   proves the UART3 + Modbus layers were already correct.
 *
 *   => There is NO automatic direction circuit on this board.  Direction is
 *      driven by software on P4.6.  The earlier "BL3085A auto-direction"
 *      assumption was WRONG and has been removed everywhere.
 * ========================================================================== */
#define BOARD_UART              3            /* UART3                        */
#define BOARD_UART_BAUD         9600UL
#define BOARD_UART_TIMER2_1T    1            /* 1T mode => reload = 0xFD8F   */

#define BOARD_RS485_DE_ENABLE   1            /* 1 = software DE (MEASURED)   */
#define BOARD_PIN_RS485_DE      P46          /* MCU pin 42, via R12 1k       */
#define BOARD_RS485_DE_ACTIVE   1            /* DE = 1 -> driver on (TX)     */
#define BOARD_RS485_RE_TIED_DE  1            /* /RE is tied to DE on the PCB */
                                             /* -> RX is deaf while TX runs  */

/* --------------------------------------------------------------------------
 * 4.1 Transmit tail delay (see rs485_link.c for the full reasoning)
 *
 * The STC8G datasheet (section 13.4.1) states that S3TI "is set by the
 * hardware automatically at the beginning of the stop bit transmittion".
 * So when the last S3TI appears, one stop bit is STILL ON THE WIRE.
 * Releasing DE at that instant chops the stop bit and the host sees a
 * framing error, so the firmware waits an extra tail delay first.
 *
 * At 9600 8N1 one bit time is 104.2 us and 3.5 characters are 3.65 ms; the
 * tail delay must sit strictly between those two bounds.
 *
 * SIZING - counted from the generated assembly (build/rs485_link.asm), not
 * estimated.  Inner iteration = 10 machine cycles, outer iteration =
 * 1+1+2+2 + 20*10 + 3 + 2 = 211 cycles.  30 * 211 = 6330 cycles.
 * At 24 MHz 1T one machine cycle is 41.67 ns, so the delay is ~264 us,
 * i.e. 2.5 bit times: past the stop bit, far inside t3.5.  Even a 2x error
 * in either direction keeps it inside the window.
 * -------------------------------------------------------------------------- */
#define BOARD_RS485_TAIL_OUTER  30           /* 30 * 211 cyc = 6330 = 264 us */
#define BOARD_RS485_TAIL_INNER  20           /* inner nop/loop count         */

/* Modbus slave framing ------------------------------------------------------
 * 9600 8N1: one character = 10 bits = 1.0417 ms.
 * t3.5 == 3.65 ms -> the firmware uses a 4 ms inter-frame silence timeout.
 * -------------------------------------------------------------------------- */
#define BOARD_MODBUS_GAP_MS     4
#define BOARD_MODBUS_BUF_SIZE   32           /* largest request: 17 bytes     */
#define BOARD_REPLY_MAX         40           /* largest reply frame we build  */

/* ==========================================================================
 * 5. Slave address (DIP switch S1)
 * ========================================================================== */
#define BOARD_ADDR_USE_DIP      0            /* 0 = use BOARD_ADDR_FIXED      */
#define BOARD_ADDR_FIXED        0x01         /* 0x01 .. 0x10                  */
#define BOARD_ADDR_DIP_ALL_ZERO_IS_1  1      /* S1 = 0000 -> address 0x01     */

/* ==========================================================================
 * 6. Status LEDs
 * --------------------------------------------------------------------------
 * The LED pins have NOT been measured yet.  Driving an unknown pin is a real
 * risk on this board (a pin could belong to an enable signal), so LED output
 * is compiled out by default.  After measuring, set the two pins and switch
 * BOARD_LED_ENABLE to 1.
 * ========================================================================== */
#define BOARD_LED_ENABLE        0            /* 0 = do not touch the pins */
#define BOARD_PIN_LED_1         P20          /* assumed, NOT measured    */
#define BOARD_PIN_LED_2         P21          /* assumed, NOT measured    */
#define BOARD_LED_ACTIVE_LOW    0            /* 1 = sinking LEDs         */
#define BOARD_LED_HEARTBEAT_MS  500          /* toggle period in IDLE    */

/* ==========================================================================
 * 7. DIP switch pins (only read when BOARD_ADDR_USE_DIP == 1)
 * ========================================================================== */
#define BOARD_PIN_DIP_1         P10
#define BOARD_PIN_DIP_2         P11
#define BOARD_PIN_DIP_3         P12
#define BOARD_PIN_DIP_4         P13
#define BOARD_DIP_ACTIVE_LOW    1            /* switch to GND -> bit = 1     */

/* ==========================================================================
 * 8. PHYSICAL SAFETY LIMITS  -- do not relax
 * ========================================================================== */
#define BOARD_PULSE_DEFAULT_MS  300          /* nominal unlock pulse         */
#define BOARD_PULSE_MIN_MS      100          /* smallest accepted pulse      */
#define BOARD_PULSE_MAX_MS      500          /* HARD CEILING, never exceed   */
#define BOARD_JOG_PULSE_MS      200          /* fixed pulse for jog test     */
#define BOARD_COOLDOWN_MS       200          /* minimum off time after a pulse */
#define BOARD_TIMER0_TICK_HZ    1000         /* 1 ms system tick             */

/* Periodic re-write of the OFF pattern while idle.  Guards against a
 * 74HC595 corrupted by ESD / supply transients while the locks are idle.   */
#define BOARD_IDLE_REFRESH_MS   500

/* --------------------------------------------------------------------------
 * 8.1 RAW24 diagnostic hold envelope
 *
 *     This is a SEPARATE envelope from BOARD_PULSE_MAX_MS above, and it does
 *     NOT relax it.  The business unlock path keeps its 100..500 ms ceiling
 *     and still rejects anything longer instead of clamping.
 *
 *     RAW24 exists to hold one static 24-bit word while a meter is read
 *     (E87 route: black-box line mapping instead of circuit reverse
 *     engineering).  A meter needs seconds, not milliseconds, so the ceiling
 *     is 5 s.  The trade is bounded explicitly:
 *       - RAW24 is refused unless the output machine is IDLE;
 *       - it is mutually exclusive with the business profiles;
 *       - business unlock/jog is refused while it holds;
 *       - it is cleared by ESTOP and by any reset;
 *       - it is expected to be used with 12 V disconnected and the lock
 *         harnesses unplugged (see docs/BENCH_TEST_PLAN.md stage RAW).
 *
 *     Do not copy these numbers into a production unlock path.
 * -------------------------------------------------------------------------- */
#define BOARD_RAW24_HOLD_DEFAULT_MS  1000
#define BOARD_RAW24_HOLD_MIN_MS        50
#define BOARD_RAW24_HOLD_MAX_MS      5000

/* ==========================================================================
 * 9. Firmware identity
 *
 *    Two DIFFERENT numbers are in use.  Keep them separate:
 *
 *    a) FW_VERSION register  = (MAJOR << 8) | MINOR  -> 0x0105
 *       This is what the firmware reports at holding register 0x0004.
 *       It is a two-byte (major.minor) register value, nothing more.
 *
 *       DO NOT CONFUSE with the COMMAND-register space:
 *         FW_VERSION lives at HOLDING register 0x0004 (read with FC03).
 *         CMD_PROFILE_EXECUTE lives at COMMAND register 0x0105 (write with
 *         FC10).  The numbers coincide; the register spaces do not.
 *
 *    b) Release artefacts     = the zip / documentation label "v1.2.2".
 *       "1.2.2" reads as "the 1.x engineering line, fourth revision" and is
 *       NOT a three-field semver that maps onto the register above.
 *
 *    History:
 *      register 0x0101 / label v1.0.1 : RS485 software direction on P4.6.
 *      register 0x0102 / label v1.1.0 : multi-profile addressing, output
 *        pattern engine, per-channel polarity, CUSTOM table, host
 *        calibration tooling.
 *      register 0x0103 / label v1.2.0 : RAW24 diagnostic mode (literal
 *        24-bit mask + bounded hold), RAW24 status registers, host `raw`
 *        commands and the line-mapping data source.
 *      register 0x0104 / label v1.2.1 : FIX -- profile_capability() did not
 *        advertise CAP_RAW24_HOLD (bit10).
 *      register 0x0105 / label v1.2.2 : FIX -- configuration mutex.  FC10
 *        PROFILE_EXECUTE / POLARITY / CUSTOM_SET could mutate firmware state
 *        during a RAW24 hold: PROFILE_EXECUTE called profile_select() before
 *        the RAW24 test, and POLARITY / CUSTOM_SET only tested
 *        safety_state(), which stays IDLE during a RAW24 hold.  All three now
 *        refuse with DEVICE_BUSY before writing anything.
 * ========================================================================== */
#define BOARD_FW_VERSION_MAJOR  1
#define BOARD_FW_VERSION_MINOR  5
#define BOARD_FW_VERSION        ((BOARD_FW_VERSION_MAJOR << 8) | BOARD_FW_VERSION_MINOR)
#define BOARD_MODEL_NAME        "ADH814E-V1.0"

/* ==========================================================================
 * 10. Helper: build the OFF pattern for a single role
 *     0 active level -> that bit must be 1 to be OFF
 * ========================================================================== */
#if (ROW_ACTIVE_LEVEL == 0)
#define BOARD_ROW_OFF_LEVEL     1
#else
#define BOARD_ROW_OFF_LEVEL     0
#endif
#if (COL_ACTIVE_LEVEL == 0)
#define BOARD_COL_OFF_LEVEL     1
#else
#define BOARD_COL_OFF_LEVEL     0
#endif

/* ==========================================================================
 * 11. Target-only includes (kept last so this header stays host-safe)
 * ========================================================================== */
#if BOARD_HOST_TEST
/* Host unit-test build: neutralise the SDCC storage-class keywords and fake
 * the few port bits the pure-logic modules never actually use. */
#ifndef __code
#define __code
#endif
#ifndef __data
#define __data
#endif
#ifndef __xdata
#define __xdata
#endif
#else
#include "stc8g_regs.h"
#endif

#endif /* BOARD_CONFIG_H */
