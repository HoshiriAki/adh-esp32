/*
 * board_io.h  --  DIP-switch slave address, status LEDs, status outputs
 */
#ifndef BOARD_IO_H
#define BOARD_IO_H

#include <stdint.h>
#include "board_config.h"

/** Configure the DIP inputs and the LED outputs, then switch the LEDs off. */
void io_init(void);

/** @return the Modbus slave address decoded from the DIP switch. */
uint8_t io_read_address(void);

/** Drive the two status LEDs. */
void io_set_led1(uint8_t on);
void io_set_led2(uint8_t on);

/**
 * Maintenance blink pattern driven from the main loop.
 *  - LED1: heartbeat, toggles every BOARD_LED_HEARTBEAT_MS while idle
 *  - LED2: on while a pulse is in progress, double-blink while cooling
 */
void io_update_leds(void);

#endif /* BOARD_IO_H */
