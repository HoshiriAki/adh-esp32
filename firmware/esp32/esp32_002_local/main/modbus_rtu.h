#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RTU_IDENTITY_REQUEST_SIZE = 8,
    RTU_IDENTITY_REPLY_SIZE = 31,
    RTU_E100_REQUEST_SIZE = 15,
    RTU_E100_ACK_SIZE = 8,
    RTU_E100_HOLD_MS = 200,
};

typedef struct {
    uint16_t fw_version;
    uint16_t model_code;
    uint16_t capability;
} rtu_identity_t;

typedef enum {
    RTU_OK,
    RTU_BAD_LENGTH,
    RTU_BAD_CRC,
    RTU_BAD_ADDRESS,
    RTU_BAD_FUNCTION,
    RTU_BAD_DATA,
    RTU_EXCEPTION,
} rtu_result_t;

uint16_t rtu_crc16(const uint8_t *bytes, size_t length);
void rtu_make_identity_request(uint8_t out[RTU_IDENTITY_REQUEST_SIZE]);
rtu_result_t rtu_read_identity(const uint8_t *reply, size_t length, rtu_identity_t *identity);
bool rtu_is_e100_identity(const rtu_identity_t *identity);
bool rtu_make_e100_request(uint8_t row, uint8_t column, uint8_t out[RTU_E100_REQUEST_SIZE]);
rtu_result_t rtu_read_e100_ack(const uint8_t *reply, size_t length,
                              const uint8_t request[RTU_E100_REQUEST_SIZE], uint8_t *exception);
