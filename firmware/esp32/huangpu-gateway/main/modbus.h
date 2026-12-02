#pragma once
#include <stddef.h>
#include <stdint.h>

enum mb_result { MB_OK, MB_ARGUMENT, MB_LENGTH, MB_CRC, MB_ADDRESS, MB_FUNCTION, MB_EXCEPTION };
uint16_t mb_crc16(const uint8_t *data, size_t len);
int mb_read_request(uint8_t address, uint16_t start, uint16_t count, uint8_t out[8]);
int mb_read_response(uint8_t address, uint16_t count, const uint8_t *frame, size_t len,
                     uint16_t *values, uint8_t *exception);
