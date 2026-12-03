#include "modbus_rtu.h"
#include <string.h>

enum {
    ADH_UNIT = 1,
    FC_READ_HOLDING = 0x03,
    FC_WRITE_MULTIPLE = 0x10,
    FC_EXCEPTION = 0x80,
    FW_REGISTER = 0x0004,
    MODEL_REGISTER = 0x0005,
    CAPABILITY_REGISTER = 0x0010,
    IDENTITY_REGISTER_COUNT = CAPABILITY_REGISTER - FW_REGISTER + 1,
    RAW24_REGISTER = 0x0109,
    RAW24_REGISTER_COUNT = 3,
    E100_W5_MASK = 0x7c00,
    E100_FW = 0x0105,
    E100_MODEL = 0x0814,
    E100_CAPABILITY = 0x079f,
};

// Modbus CRC16 from PR #9. The wire order is low byte first.
uint16_t rtu_crc16(const uint8_t *bytes, size_t length)
{
    uint16_t crc = 0xffff;
    while (length--) {
        crc ^= *bytes++;
        for (unsigned bit = 0; bit < 8; bit++) {
            crc = (crc & 1) ? (crc >> 1) ^ 0xa001 : crc >> 1;
        }
    }
    return crc;
}

static void append_crc(uint8_t *frame, size_t length)
{
    uint16_t crc = rtu_crc16(frame, length - 2);
    frame[length - 2] = (uint8_t)crc;
    frame[length - 1] = (uint8_t)(crc >> 8);
}

static uint16_t read_register(const uint8_t *reply, unsigned reg)
{
    unsigned offset = 3 + (reg - FW_REGISTER) * 2;
    return ((uint16_t)reply[offset] << 8) | reply[offset + 1];
}

static rtu_result_t check_reply(const uint8_t *reply, size_t length, uint8_t function,
                                size_t expected_length)
{
    if (length != expected_length && length != 5) {
        return RTU_BAD_LENGTH;
    }
    if (rtu_crc16(reply, length) != 0) {
        return RTU_BAD_CRC;
    }
    if (reply[0] != ADH_UNIT) {
        return RTU_BAD_ADDRESS;
    }
    if (reply[1] == (function | FC_EXCEPTION)) {
        return length == 5 ? RTU_EXCEPTION : RTU_BAD_LENGTH;
    }
    if (reply[1] != function) {
        return RTU_BAD_FUNCTION;
    }
    return length == expected_length ? RTU_OK : RTU_BAD_LENGTH;
}

void rtu_make_identity_request(uint8_t out[RTU_IDENTITY_REQUEST_SIZE])
{
    // PR #8 reads the three fields with one contiguous FC03 request.
    const uint8_t frame[RTU_IDENTITY_REQUEST_SIZE] = {
        ADH_UNIT, FC_READ_HOLDING, 0, FW_REGISTER, 0, IDENTITY_REGISTER_COUNT, 0, 0,
    };
    memcpy(out, frame, sizeof frame);
    append_crc(out, sizeof frame);
}

rtu_result_t rtu_read_identity(const uint8_t *reply, size_t length, rtu_identity_t *identity)
{
    rtu_result_t result = check_reply(reply, length, FC_READ_HOLDING, RTU_IDENTITY_REPLY_SIZE);
    if (result != RTU_OK) {
        return result;
    }
    if (reply[2] != IDENTITY_REGISTER_COUNT * 2) {
        return RTU_BAD_DATA;
    }
    *identity = (rtu_identity_t){
        .fw_version = read_register(reply, FW_REGISTER),
        .model_code = read_register(reply, MODEL_REGISTER),
        .capability = read_register(reply, CAPABILITY_REGISTER),
    };
    return RTU_OK;
}

bool rtu_is_e100_identity(const rtu_identity_t *identity)
{
    return identity->fw_version == E100_FW &&
           identity->model_code == E100_MODEL &&
           identity->capability == E100_CAPABILITY;
}

bool rtu_make_e100_request(uint8_t row, uint8_t column, uint8_t out[RTU_E100_REQUEST_SIZE])
{
    if (row < 1 || row > 10 || column < 1 || column > 4) {
        return false;
    }

    // E100 confirmed this direction and polarity for all 40 physical cells.
    unsigned w5 = 10 + ((unsigned)row - 1) / 2;
    unsigned w8 = ((row % 2) == 0 ? 4u : 0u) + column - 1;
    uint16_t mask = (E100_W5_MASK & ~(1u << w5)) | (1u << w8);
    const uint8_t frame[RTU_E100_REQUEST_SIZE] = {
        ADH_UNIT, FC_WRITE_MULTIPLE, RAW24_REGISTER >> 8, RAW24_REGISTER & 0xff,
        0, RAW24_REGISTER_COUNT, RAW24_REGISTER_COUNT * 2,
        0, 0, mask >> 8, mask & 0xff,
        RTU_E100_HOLD_MS >> 8, RTU_E100_HOLD_MS & 0xff, 0, 0,
    };
    memcpy(out, frame, sizeof frame);
    append_crc(out, sizeof frame);
    return true;
}

rtu_result_t rtu_read_e100_ack(const uint8_t *reply, size_t length,
                              const uint8_t request[RTU_E100_REQUEST_SIZE], uint8_t *exception)
{
    rtu_result_t result = check_reply(reply, length, FC_WRITE_MULTIPLE, RTU_E100_ACK_SIZE);
    *exception = result == RTU_EXCEPTION ? reply[2] : 0;
    if (result == RTU_OK && memcmp(request, reply, RTU_E100_ACK_SIZE - 2) != 0) {
        return RTU_BAD_DATA;
    }
    return result;
}
