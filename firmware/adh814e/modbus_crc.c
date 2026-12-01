/*
 * modbus_crc.c  --  CRC16/MODBUS
 *
 * Nibble-table implementation: 16 entries x 2 bytes = 32 bytes of code space
 * and 8 bit-operations per byte.  On a 24 MHz 8051 that is roughly 1 us per
 * byte, i.e. ~20 us for a full 20-byte frame.
 */
#include "modbus_crc.h"
#include "board_config.h"   /* host builds neutralise the __code keyword */

/*
 * Nibble lookup table for CRC16/MODBUS.
 *
 * Entry i is the CRC contribution of the 4-bit value i, i.e. the value that
 * results from running four shift/xor steps of the reflected polynomial
 * 0xA001 starting from i.  Processing two nibbles per byte turns the usual
 * eight-iteration bit loop into two table lookups.
 */
static const uint16_t __code s_crc_nibble[16] = {
    0x0000, 0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401,
    0xA001, 0x6C00, 0x7800, 0xB401, 0x5000, 0x9C01, 0x8801, 0x4400
};

uint16_t modbus_crc16_update(uint16_t crc, uint8_t byte)
{
    uint8_t i;

    crc ^= byte;
    for (i = 0; i < 2; i++) {
        uint8_t idx = (uint8_t)(crc & 0x0F);
        crc >>= 4;
        crc ^= s_crc_nibble[idx];
    }
    return crc;
}

uint16_t modbus_crc16(const uint8_t *data, uint8_t len)
{
    uint16_t crc = 0xFFFF;
    uint8_t i;

    for (i = 0; i < len; i++)
        crc = modbus_crc16_update(crc, data[i]);

    return crc;
}
