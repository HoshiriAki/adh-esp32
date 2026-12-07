#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "modbus_rtu.h"
#include "test_adh_e100_vectors.h"

static void set_crc(uint8_t *frame, size_t length)
{
    uint16_t crc = rtu_crc16(frame, length - 2);
    frame[length - 2] = (uint8_t)crc;
    frame[length - 1] = (uint8_t)(crc >> 8);
}

static void test_all_field_vectors(void)
{
    uint8_t frame[RTU_E100_REQUEST_SIZE];
    for (uint8_t row = 1; row <= 10; row++) {
        for (uint8_t column = 1; column <= 4; column++) {
            assert(rtu_make_e100_request(row, column, frame));
            assert(memcmp(frame, e100_field_tx[row - 1][column - 1], sizeof frame) == 0);
            uint8_t exception;
            assert(rtu_read_e100_ack(e100_field_ack, sizeof e100_field_ack,
                                     frame, &exception) == RTU_OK);
            assert(exception == 0);
        }
    }
    puts("E100: all 40 generated frames match the recorded TX byte-for-byte and accept the recorded ACK");
}

static void test_invalid_coordinates(void)
{
    static const uint8_t invalid[][2] = {
        {0, 1}, {1, 0}, {0, 0}, {11, 4}, {10, 5}, {UINT8_MAX, 1}, {1, UINT8_MAX},
    };
    uint8_t frame[RTU_E100_REQUEST_SIZE] = {0};
    uint8_t empty[sizeof frame] = {0};
    for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
        assert(!rtu_make_e100_request(invalid[i][0], invalid[i][1], frame));
        assert(memcmp(frame, empty, sizeof frame) == 0);
    }
    puts("Coordinates: seven invalid inputs rejected without constructing a frame");
}

static void test_identity(void)
{
    const uint8_t expected[] = {0x01, 0x03, 0x00, 0x04, 0x00, 0x0d, 0xc5, 0xce};
    uint8_t request[RTU_IDENTITY_REQUEST_SIZE];
    rtu_make_identity_request(request);
    assert(memcmp(request, expected, sizeof expected) == 0);

    // Synthetic shape with independent non-identity registers left zero.
    uint8_t response[RTU_IDENTITY_REPLY_SIZE] = {
        [0] = 1, [1] = 3, [2] = 26, [3] = 0x01, [4] = 0x05,
        [5] = 0x08, [6] = 0x14, [27] = 0x07, [28] = 0x9f,
    };
    set_crc(response, sizeof response);
    rtu_identity_t identity;
    assert(rtu_read_identity(response, sizeof response, &identity) == RTU_OK);
    assert(rtu_is_e100_identity(&identity));
    assert(rtu_read_identity(response, sizeof response - 1, &identity) == RTU_BAD_LENGTH);

    const unsigned identity_offsets[] = {4, 6, 28};
    for (unsigned i = 0; i < sizeof identity_offsets / sizeof identity_offsets[0]; i++) {
        uint8_t *field = &response[identity_offsets[i]];
        *field ^= 1;
        assert(rtu_read_identity(response, sizeof response, &identity) == RTU_BAD_CRC);
        set_crc(response, sizeof response);
        assert(rtu_read_identity(response, sizeof response, &identity) == RTU_OK);
        assert(!rtu_is_e100_identity(&identity));
        *field ^= 1;
        set_crc(response, sizeof response);
    }
    response[2] = 24;
    set_crc(response, sizeof response);
    assert(rtu_read_identity(response, sizeof response, &identity) == RTU_BAD_DATA);
    puts("Identity: exact FC03 TX, all three mismatch cases, CRC, size and byte count passed");
}

static void test_ack_rejections(void)
{
    const uint8_t *request = e100_field_tx[0][0];
    uint8_t exception;
    uint8_t reply[RTU_E100_ACK_SIZE];
    memcpy(reply, e100_field_ack, sizeof reply);
    assert(rtu_read_e100_ack(reply, sizeof reply - 1, request, &exception) == RTU_BAD_LENGTH);

    reply[7] ^= 1;
    assert(rtu_read_e100_ack(reply, sizeof reply, request, &exception) == RTU_BAD_CRC);
    reply[0] = 2;
    set_crc(reply, sizeof reply);
    assert(rtu_read_e100_ack(reply, sizeof reply, request, &exception) == RTU_BAD_ADDRESS);
    memcpy(reply, e100_field_ack, sizeof reply);
    reply[1] = 3;
    set_crc(reply, sizeof reply);
    assert(rtu_read_e100_ack(reply, sizeof reply, request, &exception) == RTU_BAD_FUNCTION);
    memcpy(reply, e100_field_ack, sizeof reply);
    reply[3] = 0x08;
    set_crc(reply, sizeof reply);
    assert(rtu_read_e100_ack(reply, sizeof reply, request, &exception) == RTU_BAD_DATA);
    memcpy(reply, e100_field_ack, sizeof reply);
    reply[5] = 2;
    set_crc(reply, sizeof reply);
    assert(rtu_read_e100_ack(reply, sizeof reply, request, &exception) == RTU_BAD_DATA);

    uint8_t refused[] = {0x01, 0x90, 0x06, 0, 0};
    set_crc(refused, sizeof refused);
    assert(rtu_read_e100_ack(refused, sizeof refused, request, &exception) == RTU_EXCEPTION);
    assert(exception == 6);
    refused[3] ^= 1;
    assert(rtu_read_e100_ack(refused, sizeof refused, request, &exception) == RTU_BAD_CRC);
    assert(exception == 0);
    puts("ACK: truncated, corrupt, wrong address/function/register/count, and exception cases passed");
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--mutation-crc") == 0) {
        /* Observe the corrupt ACK being accepted, not a valid ACK being rejected. */
        test_ack_rejections();
        return 0;
    }
    assert(argc == 1);
    test_all_field_vectors();
    test_invalid_coordinates();
    test_identity();
    test_ack_rejections();
    return 0;
}
