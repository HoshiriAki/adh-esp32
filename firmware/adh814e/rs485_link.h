/*
 * rs485_link.h  --  UART3 driver + Modbus RTU frame assembly (RS485)
 *
 * Hardware: UART3 @ 9600 8N1 on P0.0 (RXD3) / P0.1 (TXD3).
 *           Transceiver U2 = 3085A, with /RE and DE tied together on the
 *           board and driven from MCU pin 42 = P4.6 through R12 (1k).
 *
 *           DIRECTION IS CONTROLLED BY SOFTWARE on P4.6:
 *               P4.6 = 1  ->  DE = 1, /RE = 1  ->  driver on  (transmit)
 *               P4.6 = 0  ->  DE = 0, /RE = 0  ->  receive
 *
 *           There is no automatic direction circuit on this board; that
 *           assumption was disproved by measurement (DE sat at ~0.01 V and
 *           no byte ever reached the RS485 side).
 *
 * Frame delimiting follows Modbus RTU: a frame ends when the line has been
 * silent for 3.5 character times.  At 9600 8N1 one character is 1.0417 ms,
 * so the firmware uses a 4 ms silence timeout (BOARD_MODBUS_GAP_MS).
 */
#ifndef RS485_LINK_H
#define RS485_LINK_H

#include <stdint.h>
#include "board_config.h"

/** Configure P4.6 (direction), P_SW2, UART3 and the baud generator. */
void link_init(uint8_t slave_addr);

/**
 * Release the RS485 bus as early as possible.
 *
 * MUST be called from main() before any other initialisation.  On STC8G the
 * port latches reset to 1, so P4.6 is HIGH before the firmware runs, which
 * would hold U2's driver enabled (DE=1) and keep the local node driving the
 * bus during the whole start-up sequence.  One write here puts the
 * transceiver back into receive mode before anything else happens.
 *
 * The pin stays in its reset mode (quasi-bidirectional) at this point, which
 * sinks the ~1 mA that R12 lets through quite happily; link_init() later
 * switches it to push-pull.  Do NOT reorder these two calls.
 */
void link_early_bus_release(void);

/**
 * Poll the link.  Called from the main loop as fast as possible.
 * When a complete frame has been received it is validated and handed to the
 * Modbus layer, and any reply is transmitted (with DE asserted for exactly
 * the duration of the frame) before returning.
 */
void link_poll(void);

/** @return 1 while a frame is being assembled. */
uint8_t link_frame_ready(void);

/** @return the number of complete frames processed since power-up. */
uint16_t link_frame_count(void);

/** @return 1 if at least one byte has been received since power-up. */
uint8_t link_activity_seen(void);

#endif /* RS485_LINK_H */
