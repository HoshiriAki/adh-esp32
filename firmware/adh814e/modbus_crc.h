/*
 * modbus_crc.h  --  CRC16/MODBUS (poly 0xA001, init 0xFFFF, reflected)
 *
 * Pure function, no hardware access, host-testable.
 */
#ifndef MODBUS_CRC_H
#define MODBUS_CRC_H

#include <stdint.h>

/**
 * @param data  pointer to the bytes to check
 * @param len   number of bytes
 * @return      CRC16/MODBUS of data[0..len-1]
 *
 * The value is returned in "wire order": the low byte is transmitted first,
 * so a frame ends with  crc & 0xFF, crc >> 8.
 */
uint16_t modbus_crc16(const uint8_t *data, uint8_t len);

/** Incremental version: feed bytes one at a time, start with 0xFFFF. */
uint16_t modbus_crc16_update(uint16_t crc, uint8_t byte);

#endif /* MODBUS_CRC_H */
