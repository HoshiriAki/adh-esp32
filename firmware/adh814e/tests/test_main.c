/*
 * test_main.c  --  host-side unit tests for the hardware-independent logic
 *
 * Built with gcc and -DBOARD_HOST_TEST=1, so none of the SFR headers are
 * needed.  The safety API is replaced by the stubs in test_stubs.c.
 *
 * Run with:  make -C tests run
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "board_config.h"
#include "modbus_crc.h"
#include "matrix_map.h"
#include "modbus_slave.h"
#include "timer_safety.h"
#include "profile.h"
#include "address_resolver.h"
#include "driver_map.h"
#include "output_engine.h"
#include "raw24.h"
#include "test_stubs.h"

static int g_fail;
static int g_checks;

#define CHECK(cond, msg)                                                   \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, (msg));       \
            g_fail++;                                                      \
        }                                                                  \
    } while (0)

#define CHECK_EQ(a, b, msg)                                                \
    do {                                                                   \
        long long _a = (long long)(a), _b = (long long)(b);                \
        g_checks++;                                                        \
        if (_a != _b) {                                                    \
            printf("  FAIL %s:%d  %s (got %lld, want %lld)\n",             \
                   __FILE__, __LINE__, (msg), _a, _b);                     \
            g_fail++;                                                      \
        }                                                                  \
    } while (0)

/* ------------------------------------------------------------------ */
/* Board configuration invariants                                     */
/* ------------------------------------------------------------------ */
static void test_config(void)
{
    printf("board configuration\n");
    CHECK_EQ(BOARD_PULSE_MAX_MS, 500, "hard pulse ceiling is 500 ms");
    CHECK_EQ(BOARD_PULSE_DEFAULT_MS, 300, "default pulse is 300 ms");
    CHECK_EQ(BOARD_COOLDOWN_MS, 200, "cooldown is 200 ms");
    CHECK_EQ(BOARD_JOG_PULSE_MS, 200, "jog pulse is 200 ms");
    CHECK(BOARD_JOG_PULSE_MS >= BOARD_PULSE_MIN_MS, "jog above minimum");
    CHECK(BOARD_JOG_PULSE_MS <= BOARD_PULSE_MAX_MS, "jog under ceiling");
    CHECK(BOARD_PULSE_DEFAULT_MS >= BOARD_PULSE_MIN_MS, "default above min");
    CHECK(BOARD_PULSE_DEFAULT_MS <= BOARD_PULSE_MAX_MS, "default under ceiling");
    CHECK_EQ(BOARD_ROWS * BOARD_COLS, 100, "100 cells");
    CHECK_EQ(BOARD_FOSC_HZ, 24000000UL, "FOSC is 24 MHz");
    CHECK_EQ(BOARD_595_BIT_COUNT, 24, "24 shift-register bits");

    /* ---- RS485 direction control (regression guard for the P4.6 fix) ----
     * These three assertions exist because the shipped-faulty firmware had
     * BOARD_RS485_DE_ENABLE = 0 plus a "auto-direction transceiver" comment.
     * A future refactor must not silently switch the direction pin back off. */
    CHECK_EQ(BOARD_RS485_DE_ENABLE, 1, "RS485 direction is software driven");
    CHECK_EQ(BOARD_RS485_DE_ACTIVE, 1, "DE is active high");
    CHECK_EQ(BOARD_RS485_RE_TIED_DE, 1, "/RE is tied to DE on this board");

    /* The transmit tail delay must exceed one bit time and stay below t3.5.
     * One bit at 9600 8N1 = 104.17 us, three and a half characters = 3.65 ms.
     * The loop was measured at 211 machine cycles per outer iteration and
     * 41.67 ns per cycle at 24 MHz. */
    {
        unsigned long cycles = (unsigned long)BOARD_RS485_TAIL_OUTER * 211UL;
        unsigned long ns = cycles * 1000UL / 24UL;      /* ns at 24 MHz */
        CHECK(ns > 104167UL, "tail delay longer than one bit time");
        CHECK(ns < 3650000UL, "tail delay shorter than t3.5");
    }

    /* Frame timing for 9600 8N1 */
    CHECK_EQ(BOARD_UART_BAUD, 9600UL, "baud rate is 9600");
    CHECK(BOARD_MODBUS_GAP_MS * 1000UL > 3650UL, "frame gap covers t3.5");
}

/* ------------------------------------------------------------------ */
/* CRC16/MODBUS                                                       */
/* ------------------------------------------------------------------ */
static void test_crc(void)
{
    static const uint8_t vec[] = "123456789";
    uint16_t crc = modbus_crc16(vec, 9);

    printf("CRC16/MODBUS\n");
    /* Standard check value: poly 0xA001, init 0xFFFF, reflected. */
    CHECK_EQ(crc, 0x4B37, "check value for \"123456789\"");

    /* Every request frame quoted in PROTOCOL.md is verified here, so the
     * documentation can never drift away from the implementation. */
    {
        static const uint8_t f[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x10};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x0644, "status query CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x03, 0x00, 0x08, 0x00, 0x02};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xC945, "partial status CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x00, 0x00, 0x01};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xF649, "open cell 1 CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x00, 0x00, 0x64};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xDD89, "open cell 100 CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x02, 0x00, 0x01};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x36E8, "e-stop CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x03, 0x00, 0x05};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x35B8, "jog bit 5 CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x03, 0x00, 0x0A};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x31F8, "jog bit 10 CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x03, 0x00, 0x02,
                                    0x04, 0x00, 0x00, 0x00, 0x0A};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x2D3E, "dual jog CRC");
    }
    {
        uint16_t c = 0xFFFF;
        uint8_t i;
        for (i = 0; i < 9; i++)
            c = modbus_crc16_update(c, vec[i]);
        CHECK_EQ(c, 0x4B37, "incremental CRC agrees with buffer CRC");
    }

    /* ---- v1.1.0 profile-extension frames quoted in PROTOCOL.md ----
     *
     * Every frame a human might copy out of the protocol document is checked
     * here, so the doc cannot drift away from the implementation.  A reviewer
     * found 12 of these wrong once; that is exactly what this block prevents
     * from happening again. */
    {
        static const uint8_t f[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x14};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xC545,
                 "20-register status query CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x03, 0x00, 0x0D, 0x00, 0x07};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xCB95, "profile block query CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x04, 0x00, 0x00};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xF7C9, "select P00 CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x04, 0x00, 0x01};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x3708, "select P01 CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x04, 0x00, 0x02};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x3648, "select P02 CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x04, 0x00, 0x03};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xF689, "select P03 CRC");
    }
    {
        /* atomic execute: P02, row 1, col 1 */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x05, 0x00, 0x03,
                                    0x06, 0x00, 0x02, 0x00, 0x01,
                                    0x00, 0x01};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xAC1B,
                 "atomic execute P02(1,1) CRC");
    }
    {
        /* polarity: bit 10 active-low */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x06, 0x00, 0x02,
                                    0x04, 0x00, 0x0A, 0x00, 0x00};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x175E,
                 "bit10 active-low CRC");
    }
    {
        /* polarity: bit 10 active-high (factory default) */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x06, 0x00, 0x02,
                                    0x04, 0x00, 0x0A, 0x00, 0x01};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xD79F,
                 "bit10 active-high CRC");
    }
    {
        /* custom cell 0 = 5pin/0 + 8pin/0 */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x07, 0x00, 0x05,
                                    0x0A, 0x00, 0x00, 0x00, 0x01,
                                    0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xFFD6, "custom cell 0 CRC");
    }
    {
        /* raw pattern bit 10 */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x08, 0x00, 0x02,
                                    0x04, 0x00, 0x00, 0x04, 0x00};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x59FD, "raw bit10 CRC");
    }
    {
        /* broadcast ESTOP -- address 0x00, must differ from the unicast CRC */
        static const uint8_t f[] = {0x00, 0x06, 0x01, 0x02, 0x00, 0x01};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xE7E9, "broadcast e-stop CRC");
    }
    {
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x02, 0x00, 0x01};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x36E8, "unicast e-stop CRC");
    }

    /* ---- v1.2.0 RAW24 frames quoted in PROTOCOL.md ---- */
    {
        /* full status including the RAW24 block (25 registers) */
        static const uint8_t f[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x19};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x0084, "25-register query CRC");
    }
    {
        /* RAW24 status block 0x0014..0x0018 */
        static const uint8_t f[] = {0x01, 0x03, 0x00, 0x14, 0x00, 0x05};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xCDC5, "raw24 block query CRC");
    }
    {
        /* apply mask 0x000004 (bit2), hold 1000 ms */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                    0x06, 0x00, 0x00, 0x00, 0x04,
                                    0x03, 0xE8};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x2C73, "raw24 bit2 CRC");
    }
    {
        /* apply mask 0x000400 (bit10, the E01 anchor), hold 1000 ms */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                    0x06, 0x00, 0x00, 0x04, 0x00,
                                    0x03, 0xE8};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xDD33, "raw24 bit10 CRC");
    }
    {
        /* apply bit0, hold 1000 ms */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                    0x06, 0x00, 0x00, 0x00, 0x01,
                                    0x03, 0xE8};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x2D63, "raw24 bit0 CRC");
    }
    {
        /* apply bit0, minimum hold 50 ms */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                    0x06, 0x00, 0x00, 0x00, 0x01,
                                    0x00, 0x32};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x46E2, "raw24 min hold CRC");
    }
    {
        /* apply all 24 bits, maximum hold 5000 ms */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                    0x06, 0x00, 0xFF, 0xFF, 0xFF,
                                    0x13, 0x88};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0x352B, "raw24 all-ones CRC");
    }
    {
        /* apply with hold_ms = 0 (default) */
        static const uint8_t f[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                    0x06, 0x00, 0x00, 0x04, 0x01,
                                    0x00, 0x00};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xA362, "raw24 default hold CRC");
    }
    {
        /* release */
        static const uint8_t f[] = {0x01, 0x06, 0x01, 0x0A, 0x00, 0x01};
        CHECK_EQ(modbus_crc16(f, sizeof f), 0xF469, "raw24 release CRC");
    }
}

/* ------------------------------------------------------------------ */
/* Matrix mapping                                                     */
/* ------------------------------------------------------------------ */
static void test_mapping(void)
{
    uint32_t p;
    uint8_t  row, col;

    printf("matrix mapping\n");
    CHECK(matrix_map_is_valid(), "default bit table is self-consistent");
    CHECK_EQ(matrix_off_pattern(), 0x000000, "off pattern is all zero");

    /* Default table: row n -> bit n-1, column n -> bit 9+n. */
    CHECK(matrix_build_cell(1, 1, &p), "build row1/col1");
    CHECK_EQ(p, (1UL << 0) | (1UL << 10), "row1/col1 == bit0 | bit10");

    CHECK(matrix_build_cell(10, 10, &p), "build row10/col10");
    CHECK_EQ(p, (1UL << 9) | (1UL << 19), "row10/col10 == bit9 | bit19");

    CHECK(matrix_build_cell(3, 5, &p), "build row3/col5");
    CHECK_EQ(p, (1UL << 2) | (1UL << 14), "row3/col5 == bit2 | bit14");

    /* Out-of-range requests must be rejected, never silently clamped. */
    CHECK_EQ(matrix_build_cell(0, 1, &p), 0, "row 0 rejected");
    CHECK_EQ(matrix_build_cell(1, 0, &p), 0, "col 0 rejected");
    CHECK_EQ(matrix_build_cell(11, 1, &p), 0, "row 11 rejected");
    CHECK_EQ(matrix_build_cell(1, 11, &p), 0, "col 11 rejected");

    /* Single-bit jog */
    CHECK(matrix_build_bits(0, 0xFF, &p), "jog bit0");
    CHECK_EQ(p, 1UL << 0, "jog bit0 pattern");
    CHECK(matrix_build_bits(23, 0xFF, &p), "jog bit23");
    CHECK_EQ(p, 1UL << 23, "jog bit23 pattern");
    CHECK_EQ(matrix_build_bits(24, 0xFF, &p), 0, "jog bit24 rejected");

    /* Two-bit jog (a row bit + a column bit) */
    CHECK(matrix_build_bits(0, 10, &p), "jog bits 0+10");
    CHECK_EQ(p, (1UL << 0) | (1UL << 10), "jog bits 0+10 pattern");

    /* cell number -> row/col */
    CHECK(matrix_cell_to_rowcol(1, &row, &col), "cell 1");
    CHECK_EQ(row, 1, "cell 1 row");
    CHECK_EQ(col, 1, "cell 1 col");
    CHECK(matrix_cell_to_rowcol(100, &row, &col), "cell 100");
    CHECK_EQ(row, 10, "cell 100 row");
    CHECK_EQ(col, 10, "cell 100 col");
    CHECK(matrix_cell_to_rowcol(37, &row, &col), "cell 37");
    CHECK_EQ(row, 4, "cell 37 row");
    CHECK_EQ(col, 7, "cell 37 col");
    CHECK_EQ(matrix_cell_to_rowcol(0, &row, &col), 0, "cell 0 rejected");
    CHECK_EQ(matrix_cell_to_rowcol(101, &row, &col), 0, "cell 101 rejected");
}

/* ------------------------------------------------------------------ */
static uint8_t make_frame(uint8_t *buf, const uint8_t *pdu, uint8_t len)
{
    uint16_t crc;
    memcpy(buf, pdu, len);
    crc = modbus_crc16(buf, len);
    buf[len]     = (uint8_t)(crc & 0xFF);
    buf[len + 1] = (uint8_t)(crc >> 8);
    return (uint8_t)(len + 2);
}

/* ------------------------------------------------------------------ */
/* Modbus protocol                                                    */
/* ------------------------------------------------------------------ */
static void test_protocol(void)
{
    uint8_t req[32];
    uint8_t rsp[48];
    uint8_t n, r;

    printf("modbus protocol\n");
    modbus_init(0x01);
    stubs_reset();

    /* ---- FC 0x03 status query, 16 registers ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x10};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[0], 0x01, "fc03 reply address");
        CHECK_EQ(rsp[1], 0x03, "fc03 reply function");
        CHECK_EQ(rsp[2], 32, "fc03 byte count == 16 regs");
        CHECK_EQ(r, 37, "fc03 reply length");
        CHECK_EQ(rsp[r - 2] | (rsp[r - 1] << 8), modbus_crc16(rsp, r - 2),
                 "fc03 reply CRC");
        CHECK_EQ((rsp[3 + 3 * 2] << 8) | rsp[4 + 3 * 2], 0x01, "reg addr");
        CHECK_EQ((rsp[3 + 4 * 2] << 8) | rsp[4 + 4 * 2], BOARD_FW_VERSION,
                 "reg fwver");
        CHECK_EQ((rsp[3 + 6 * 2] << 8) | rsp[4 + 6 * 2], 10, "reg rows");
        CHECK_EQ((rsp[3 + 8 * 2] << 8) | rsp[4 + 8 * 2], 500, "reg pulse max");
        CHECK_EQ((rsp[3 + 9 * 2] << 8) | rsp[4 + 9 * 2], 300, "reg pulse default");
        CHECK_EQ((rsp[3 + 0x0C * 2] << 8) | rsp[4 + 0x0C * 2], 1, "reg map valid");
    }

    /* ---- FC 0x03 partial read ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x03, 0x00, 0x08, 0x00, 0x02};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 9, "fc03 2-reg reply length");
        CHECK_EQ((rsp[3] << 8) | rsp[4], 500, "reg 0x0008 = 500");
        CHECK_EQ((rsp[5] << 8) | rsp[6], 300, "reg 0x0009 = 300");
    }

    /* ---- FC 0x03 out-of-range ---- */
    {
        /* The readable block grew from 16 to 20 registers when the profile
         * block was added at 0x000D..0x0013, so the first illegal quantity is
         * now REG_READ_COUNT + 1.  Requesting 21 registers must be refused
         * as an ILLEGAL VALUE, and a request that STARTS inside the block but
         * extends past its end must be refused as an ILLEGAL ADDRESS. */
        static const uint8_t pdu[] = {0x01, 0x03, 0x00, 0x00,
                                      (uint8_t)((REG_READ_COUNT + 1) >> 8),
                                      (uint8_t)((REG_READ_COUNT + 1) & 0xFF)};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x83, "fc03 range exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "fc03 range exception code");
        CHECK_EQ(r, 5, "exception reply length");
    }
    {
        /* start=0x0016, qty=8 -> 0x0016+8 = 0x001E > 0x0018 (REG_READ_COUNT-1) */
        static const uint8_t pdu[] = {0x01, 0x03, 0x00, 0x16, 0x00, 0x08};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x83, "fc03 past-end exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_ADDRESS, "fc03 past-end code");
    }

    /* ---- FC 0x06 unlock cell 1, default 300 ms ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x00, 0x00, 0x01};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "fc06 echo length");
        CHECK_EQ(stubs_last_pattern(), (1UL << 0) | (1UL << 10),
                 "cell 1 pattern driven");
        CHECK_EQ(stubs_last_pulse(), 300, "default pulse 300 ms");
        CHECK_EQ(stubs_state(), LOCK_STATE_UNLOCKING, "state unlocking");
        CHECK_EQ(rsp[0], 0x01, "fc06 echo addr");
        CHECK_EQ(rsp[5], 0x01, "fc06 echo value");
    }

    /* ---- a second unlock while busy -> exception 0x06 ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x00, 0x00, 0x02};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 5, "busy exception length");
        CHECK_EQ(rsp[1], 0x86, "busy exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "busy exception code");
    }

    /* ---- pulse longer than the ceiling is rejected, nothing is driven --- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x00, 0x00, 0x02,
                                      0x04, 0x00, 0x01, 0x03, 0xE8}; /* 1000 ms */
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "overlong pulse exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "overlong pulse code");
        CHECK_EQ(stubs_last_pattern(), 0, "nothing was driven");
    }

    /* ---- FC 0x10 explicit 450 ms pulse, cell 100 ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x00, 0x00, 0x02,
                                      0x04, 0x00, 0x64, 0x01, 0xC2};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "fc10 reply length");
        CHECK_EQ(stubs_last_pulse(), 450, "explicit 450 ms accepted");
        CHECK_EQ(stubs_last_pattern(), (1UL << 9) | (1UL << 19),
                 "cell 100 pattern");
    }

    /* ---- FC 0x06 row/col form ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x01, 0x03, 0x05};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "rowcol reply length");
        CHECK_EQ(stubs_last_pattern(), (1UL << 2) | (1UL << 14), "row3/col5");
    }

    /* ---- jog: single bit 5 ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x03, 0x00, 0x05};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "jog reply length");
        CHECK_EQ(stubs_last_pattern(), 1UL << 5, "jog bit 5 pattern");
        CHECK_EQ(stubs_last_pulse(), BOARD_JOG_PULSE_MS, "jog pulse 200 ms");
    }

    /* ---- jog: single bit 7, out-of-range index rejected ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x03, 0x00, 0x07};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "jog bit 7 reply length");
        CHECK_EQ(stubs_last_pattern(), 1UL << 7, "jog single bit 7");
    }
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x03, 0x00, 0x18};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "jog bit 24 rejected");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "jog bit 24 code");
        CHECK_EQ(stubs_last_pattern(), 0, "jog bit 24 drove nothing");
    }

    /* ---- jog: two bits (a row bit and a column bit) ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x03, 0x00, 0x02,
                                      0x04, 0x00, 0x00, 0x00, 0x0A};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "dual jog reply length");
        CHECK_EQ(stubs_last_pattern(), (1UL << 0) | (1UL << 10),
                 "dual jog 0+10 pattern");
    }

    /* ---- emergency stop ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x02, 0x00, 0x01};
        stubs_set_state(LOCK_STATE_UNLOCKING);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "estop reply length");
        CHECK_EQ(stubs_estop_calls(), 1, "emergency_off was called");
        CHECK_EQ(stubs_state(), LOCK_STATE_IDLE, "state idle after estop");
    }

    /* ---- illegal function ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x04, 0x00, 0x00, 0x00, 0x01};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x84, "illegal function exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_FUNCTION, "illegal function code");
        CHECK_EQ(r, 5, "illegal function reply length");
    }

    /* ---- illegal register ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x02, 0x00, 0x00, 0x01};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "illegal register exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_ADDRESS, "illegal register code");
    }

    /* ---- bad CRC -> no reply ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x10};
        n = make_frame(req, pdu, sizeof pdu);
        req[n - 1] ^= 0xFF;
        CHECK_EQ(modbus_handle(req, n, rsp), 0, "bad CRC is dropped");
    }

    /* ---- other slave address -> no reply ---- */
    {
        static const uint8_t pdu[] = {0x02, 0x03, 0x00, 0x00, 0x00, 0x10};
        n = make_frame(req, pdu, sizeof pdu);
        CHECK_EQ(modbus_handle(req, n, rsp), 0, "foreign address ignored");
    }

    /* ---- broadcast is executed but not answered ---- */
    {
        static const uint8_t pdu[] = {0x00, 0x06, 0x01, 0x02, 0x00, 0x01};
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        CHECK_EQ(modbus_handle(req, n, rsp), 0, "broadcast has no reply");
        CHECK_EQ(stubs_estop_calls(), 1, "broadcast estop executed");
    }

    /* ---- default pulse is settable and is used by the next unlock ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x10, 0x00, 0xC8};
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        CHECK_EQ(modbus_handle(req, n, rsp), 8, "set default pulse accepted");
    }
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x00, 0x00, 0x05};
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        CHECK_EQ(modbus_handle(req, n, rsp), 8, "unlock after preset");
        CHECK_EQ(stubs_last_pulse(), 200, "preset pulse 200 ms used");
    }
    /* out-of-range preset is rejected */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x10, 0x00, 0x63};
        n = make_frame(req, pdu, sizeof pdu);
        CHECK_EQ(modbus_handle(req, n, rsp), 5, "preset 99 ms rejected");
    }

    /* ---- truncated frames are not read past their buffer ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x03, 0x00, 0x02,
                                      0x04, 0x00, 0x0A};
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "truncated FC10 rejected");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "truncated FC10 code");
    }
    /* ---- FC10 with a mismatched byte count ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x00, 0x00, 0x02,
                                      0x02, 0x00, 0x01};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "byte-count mismatch rejected");
    }
}

/* ------------------------------------------------------------------ */
/* Profiles: selection, version, validity                             */
/* ------------------------------------------------------------------ */
static void test_profile_manager(void)
{
    profile_info_t info;

    printf("profile manager\n");

    /* A freshly initialised board is on LEGACY_10X10 so that the shipped
     * v1.0.1 command behaviour is preserved bit-for-bit. */
    profile_init();
    CHECK_EQ(profile_selected(), PROFILE_ID_LEGACY,
             "power-on profile is LEGACY_10X10");
    CHECK_EQ(PROFILE_DEFAULT_ID, PROFILE_ID_LEGACY,
             "default profile constant agrees");
    CHECK(profile_is_valid(), "default profile is valid");

    profile_describe(&info);
    CHECK_EQ(info.id, PROFILE_ID_LEGACY, "describe reports the id");
    CHECK_EQ(info.version, PROFILE_TABLE_VERSION, "describe reports version");
    CHECK_EQ(info.rows, 10, "LEGACY has 10 rows");
    CHECK_EQ(info.cols, 10, "LEGACY has 10 columns");
    CHECK(info.checksum != 0, "checksum is computed");
    CHECK_EQ(info.evidence, PROFILE_EV_INFERRED, "LEGACY is only inferred");

    /* Every documented profile id must exist and be selectable. */
    CHECK_EQ(profile_select(PROFILE_ID_PAIR), PROFILE_RES_OK, "select P02");
    CHECK_EQ(profile_selected(), PROFILE_ID_PAIR, "P02 is active");
    profile_describe(&info);
    CHECK_EQ(info.rows, BOARD_CABINET_ROWS, "P02 rows = 10");
    CHECK_EQ(info.cols, BOARD_CABINET_COLS, "P02 cols = 4");
    CHECK_EQ(info.flags & PROFILE_FLAG_CABINET, PROFILE_FLAG_CABINET,
             "P02 is flagged as a cabinet profile");
    CHECK(profile_is_valid(), "P02 mapping is self-consistent");

    CHECK_EQ(profile_select(PROFILE_ID_COLUMN), PROFILE_RES_OK, "select P03");
    CHECK(profile_is_valid(), "P03 mapping is self-consistent");

    CHECK_EQ(profile_select(PROFILE_ID_RAW24), PROFILE_RES_OK, "select P00");
    CHECK(profile_is_valid(), "P00 mapping is self-consistent");

    /* An unknown id is refused and does not change the selection. */
    CHECK_EQ(profile_select(PROFILE_COUNT), PROFILE_RES_BAD_ID,
             "unknown profile id refused");
    CHECK_EQ(profile_select(0xFF), PROFILE_RES_BAD_ID,
             "0xFF profile id refused");
    CHECK_EQ(profile_selected(), PROFILE_ID_RAW24,
             "refused select leaves the profile unchanged");

    /* CUSTOM starts empty, so it must be refused: a half-built mapping is
     * never a usable addressing strategy. */
    CHECK_EQ(profile_select(PROFILE_ID_CUSTOM), PROFILE_RES_INVALID,
             "empty CUSTOM profile refused");
    CHECK_EQ(profile_selected(), PROFILE_ID_RAW24,
             "refused CUSTOM leaves the profile unchanged");

    /* Switching away and back must restore the documented default. */
    CHECK_EQ(profile_select(PROFILE_ID_LEGACY), PROFILE_RES_OK,
             "can return to LEGACY");
    CHECK_EQ(profile_selected(), PROFILE_ID_LEGACY, "LEGACY restored");

    /* Names are stable and distinct. */
    CHECK(strcmp(profile_name(PROFILE_ID_RAW24), "RAW24") == 0, "P00 name");
    CHECK(strcmp(profile_name(PROFILE_ID_LEGACY), "LEGACY_10X10") == 0,
          "P01 name");
    CHECK(strcmp(profile_name(PROFILE_ID_PAIR),
                 "CABINET_10X4_8X5_PAIR") == 0, "P02 name");
    CHECK(strcmp(profile_name(PROFILE_ID_COLUMN),
                 "CABINET_10X4_8X5_COLUMN") == 0, "P03 name");
    CHECK(strcmp(profile_name(PROFILE_ID_CUSTOM), "CUSTOM") == 0, "P04 name");

    /* Capabilities: the profile block is advertised, but the downstream
     * "idle is a verified safe state" bit must NOT be, because the MOS gate
     * bias has never been measured. */
    CHECK((profile_capability() & CAP_PROFILE_SELECT) != 0,
          "capability advertises profile selection");
    CHECK((profile_capability() & CAP_PROFILE_INFO) != 0,
          "capability advertises profile info");
    CHECK((profile_capability() & CAP_IDLE_VERIFIED) == 0,
          "idle state is NOT advertised as verified");
    CHECK((profile_capability() & CAP_MEASURED_PROFILE) == 0,
          "no profile is advertised as fully measured");
    CHECK_EQ(profile_idle_is_verified(), 0,
             "595-all-zero is not a proven physical safe state");

    /* Regression: v1.2.0 shipped the RAW24 commands but profile_capability()
     * never set bit10, so a bench board accepted RAW24 while the host tool
     * refused to use it.  The advertised capability MUST match the shipped
     * modules. */
    CHECK((profile_capability() & CAP_RAW24_HOLD) != 0,
          "capability advertises RAW24 mask+hold (bit10)");
}

/* ------------------------------------------------------------------ */
/* Profile switching is refused while the output machine is not IDLE   */
/* ------------------------------------------------------------------ */
static void test_profile_switch_guard(void)
{
    printf("profile switch guard\n");

    profile_init();
    CHECK_EQ(profile_selected(), PROFILE_ID_LEGACY, "start on LEGACY");

    /* A pulse in progress must block the switch. */
    stubs_set_state(LOCK_STATE_UNLOCKING);
    CHECK_EQ(profile_select(PROFILE_ID_PAIR), PROFILE_RES_BUSY,
             "switch refused while unlocking");
    CHECK_EQ(profile_selected(), PROFILE_ID_LEGACY,
             "profile unchanged after refused switch");

    /* So must the post-pulse cooldown. */
    stubs_set_state(LOCK_STATE_COOLING);
    CHECK_EQ(profile_select(PROFILE_ID_PAIR), PROFILE_RES_BUSY,
             "switch refused while cooling");
    CHECK_EQ(profile_selected(), PROFILE_ID_LEGACY,
             "profile unchanged after refused cooldown switch");

    /* Idle is the only state that accepts a switch. */
    stubs_set_state(LOCK_STATE_IDLE);
    CHECK_EQ(profile_select(PROFILE_ID_PAIR), PROFILE_RES_OK,
             "switch accepted while idle");
    CHECK_EQ(profile_selected(), PROFILE_ID_PAIR, "P02 active");

    profile_init();
}

/* ------------------------------------------------------------------ */
/* Address resolution: both cabinet models, all 40 cells              */
/* ------------------------------------------------------------------ */
static void test_cabinet_mapping(void)
{
    addr_slot_t s, t;
    uint8_t r, c, i, j;
    uint16_t seen[BOARD_CABINET_CELLS];
    uint8_t  n, dup;

    printf("cabinet mapping\n");

    /* ---- P02: two physical rows form one 8-slot unit ---- */
    CHECK_EQ(profile_select(PROFILE_ID_PAIR), PROFILE_RES_OK, "select P02");
    CHECK_EQ(addr_rows(), 10, "P02 addr_rows");
    CHECK_EQ(addr_cols(), 4, "P02 addr_cols");
    CHECK_EQ(addr_is_cabinet(), 1, "P02 addresses the cabinet");

    /* Row 1 col 1 -> group 0, position 0 */
    CHECK_EQ(addr_resolve(1, 1, &s), ADDR_OK, "P02 (1,1) resolves");
    CHECK_EQ(s.kind, ADDR_KIND_CABINET, "P02 slot is a cabinet slot");
    CHECK_EQ(s.conn_a, ADDR_CONN_5PIN, "P02 axis A is the 5-pin connector");
    CHECK_EQ(s.line_a, 0, "P02 (1,1) group 0");
    CHECK_EQ(s.conn_b, ADDR_CONN_8PIN, "P02 axis B is the 8-pin connector");
    CHECK_EQ(s.line_b, 0, "P02 (1,1) position 0");

    /* Row 2 col 1 -> same group, position 4 (second physical row of the pair) */
    CHECK_EQ(addr_resolve(2, 1, &s), ADDR_OK, "P02 (2,1) resolves");
    CHECK_EQ(s.line_a, 0, "P02 (2,1) still group 0");
    CHECK_EQ(s.line_b, 4, "P02 (2,1) position 4");

    /* Row 3 col 1 -> next group, position 0 */
    CHECK_EQ(addr_resolve(3, 1, &s), ADDR_OK, "P02 (3,1) resolves");
    CHECK_EQ(s.line_a, 1, "P02 (3,1) group 1");
    CHECK_EQ(s.line_b, 0, "P02 (3,1) position 0");

    /* Row 10 col 4 -> last group, last position */
    CHECK_EQ(addr_resolve(10, 4, &s), ADDR_OK, "P02 (10,4) resolves");
    CHECK_EQ(s.line_a, 4, "P02 (10,4) group 4");
    CHECK_EQ(s.line_b, 7, "P02 (10,4) position 7");

    /* Out of range must be refused, never clamped. */
    CHECK_EQ(addr_resolve(0, 1, &s), ADDR_ERR_RANGE, "P02 row 0 refused");
    CHECK_EQ(addr_resolve(11, 1, &s), ADDR_ERR_RANGE, "P02 row 11 refused");
    CHECK_EQ(addr_resolve(1, 0, &s), ADDR_ERR_RANGE, "P02 col 0 refused");
    CHECK_EQ(addr_resolve(1, 5, &s), ADDR_ERR_RANGE, "P02 col 5 refused");

    /* ---- full 40-cell traversal: every intersection distinct ---- */
    n = 0;
    for (r = 1; r <= 10; r++) {
        for (c = 1; c <= 4; c++) {
            CHECK_EQ(addr_resolve(r, c, &s), ADDR_OK, "P02 cell resolves");
            seen[n++] = (uint16_t)((s.line_a + 1) * 100 + (s.line_b + 1));
        }
    }
    CHECK_EQ(n, BOARD_CABINET_CELLS, "P02 traverses exactly 40 cells");
    dup = 0;
    for (i = 0; i < BOARD_CABINET_CELLS; i++) {
        for (j = (uint8_t)(i + 1); j < BOARD_CABINET_CELLS; j++) {
            if (seen[i] == seen[j])
                dup = 1;
        }
    }
    CHECK_EQ(dup, 0, "P02 has 40 distinct intersections");

    /* ---- P03 is a different arrangement, also covering 40 ---- */
    CHECK_EQ(profile_select(PROFILE_ID_COLUMN), PROFILE_RES_OK, "select P03");
    CHECK_EQ(addr_resolve(1, 1, &s), ADDR_OK, "P03 (1,1) resolves");
    CHECK_EQ(s.line_a, 0, "P03 (1,1) group 0");
    CHECK_EQ(s.line_b, 0, "P03 (1,1) position 0");
    CHECK_EQ(addr_resolve(2, 1, &s), ADDR_OK, "P03 (2,1) resolves");
    CHECK_EQ(s.line_a, 1, "P03 (2,1) group 1 (column-major)");
    CHECK_EQ(addr_resolve(6, 1, &s), ADDR_OK, "P03 (6,1) resolves");
    CHECK_EQ(s.line_a, 0, "P03 (6,1) wraps back to group 0");
    CHECK_EQ(s.line_b, 4, "P03 (6,1) position 4");

    n = 0;
    for (r = 1; r <= 10; r++) {
        for (c = 1; c <= 4; c++) {
            CHECK_EQ(addr_resolve(r, c, &s), ADDR_OK, "P03 cell resolves");
            seen[n++] = (uint16_t)((s.line_a + 1) * 100 + (s.line_b + 1));
        }
    }
    CHECK_EQ(n, BOARD_CABINET_CELLS, "P03 traverses exactly 40 cells");
    dup = 0;
    for (i = 0; i < BOARD_CABINET_CELLS; i++) {
        for (j = (uint8_t)(i + 1); j < BOARD_CABINET_CELLS; j++) {
            if (seen[i] == seen[j])
                dup = 1;
        }
    }
    CHECK_EQ(dup, 0, "P03 has 40 distinct intersections");

    /* P02 and P03 must actually differ, otherwise the second model is
     * pointless. */
    CHECK_EQ(profile_select(PROFILE_ID_PAIR), PROFILE_RES_OK, "P02 again");
    CHECK_EQ(addr_resolve(2, 1, &s), ADDR_OK, "P02 (2,1)");
    CHECK_EQ(profile_select(PROFILE_ID_COLUMN), PROFILE_RES_OK, "P03 again");
    CHECK_EQ(addr_resolve(2, 1, &t), ADDR_OK, "P03 (2,1)");
    CHECK(s.line_a != t.line_a, "P02 and P03 disagree on (2,1) group");
}

/* ------------------------------------------------------------------ */
/* Driver map + per-channel polarity                                  */
/* ------------------------------------------------------------------ */
static void test_driver_map(void)
{
    uint8_t bit;

    printf("driver map and polarity\n");

    /* Connector line -> 595 bit.  Bit order is the only MEASURED part of the
     * whole chain (E01: bit10 -> U9 QC). */
    CHECK_EQ(drv_line_to_bit(ADDR_CONN_8PIN, 2, &bit), DRV_OK, "8pin line 2");
    CHECK_EQ(bit, 10, "8pin line 2 -> bit 10 (the measured anchor)");
    CHECK_EQ(drv_line_to_bit(ADDR_CONN_5PIN, 0, &bit), DRV_OK, "5pin line 0");
    CHECK_EQ(bit, 0, "5pin line 0 -> bit 0");
    CHECK_EQ(drv_line_to_bit(ADDR_CONN_8PIN, 8, &bit), DRV_ERR_UNMAPPED,
             "8pin line 8 refused");
    CHECK_EQ(drv_line_to_bit(ADDR_CONN_5PIN, 5, &bit), DRV_ERR_UNMAPPED,
             "5pin line 5 refused");
    CHECK_EQ(drv_line_to_bit(0x7F, 0, &bit), DRV_ERR_BAD_CONN,
             "unknown connector refused");

    /* Legacy board tables must reproduce BOARD_ROW_BIT_LIST/COL_BIT_LIST. */
    CHECK_EQ(drv_board_line_to_bit(1, 0, &bit), DRV_OK, "legacy row 0");
    CHECK_EQ(bit, 0, "legacy row 0 -> bit 0");
    CHECK_EQ(drv_board_line_to_bit(1, 9, &bit), DRV_OK, "legacy row 9");
    CHECK_EQ(bit, 9, "legacy row 9 -> bit 9");
    CHECK_EQ(drv_board_line_to_bit(0, 0, &bit), DRV_OK, "legacy col 0");
    CHECK_EQ(bit, 10, "legacy col 0 -> bit 10");
    CHECK_EQ(drv_board_line_to_bit(0, 9, &bit), DRV_OK, "legacy col 9");
    CHECK_EQ(bit, 19, "legacy col 9 -> bit 19");
    CHECK_EQ(drv_board_line_to_bit(1, 10, &bit), DRV_ERR_UNMAPPED,
             "legacy row 10 refused");

    /* Default polarity: every channel energised by HIGH, idle word = 0.
     * This is what makes the extension bit-compatible with v1.0.1. */
    drv_polarity_reset();
    CHECK_EQ(drv_active_level(0), 1, "default level of bit0 is HIGH");
    CHECK_EQ(drv_active_level(23), 1, "default level of bit23 is HIGH");
    CHECK_EQ(drv_idle_pattern(), 0x000000UL, "default idle word is zero");
    CHECK_EQ(drv_idle_is_all_zero(), 1, "default idle word is all zero");

    /* Only bit 10 has a measured polarity. */
    CHECK_EQ(drv_polarity_known(10), 1, "bit 10 polarity is measured");
    CHECK_EQ(drv_polarity_known(0), 0, "bit 0 polarity is NOT measured");
    CHECK_EQ(drv_polarity_known_mask(), 1UL << 10, "only bit 10 is known");

    /* Configure bit 10 active-low and verify the polarity mechanics. */
    drv_set_active_level(10, 0);
    CHECK_EQ(drv_active_level(10), 0, "bit 10 now energises on LOW");
    CHECK_EQ(drv_idle_pattern(), 1UL << 10, "bit 10 idles HIGH now");
    CHECK_EQ(drv_idle_is_all_zero(), 0, "idle word is no longer zero");
    drv_set_active_level(10, 1);
    CHECK_EQ(drv_idle_pattern(), 0x000000UL, "polarity restored to default");

    /* A polarity change must change the mapping digest. */
    {
        uint16_t before = drv_checksum();
        drv_set_active_level(3, 0);
        CHECK(drv_checksum() != before, "checksum tracks polarity");
        drv_set_active_level(3, 1);
        CHECK_EQ(drv_checksum(), before, "checksum restored");
    }

    drv_polarity_reset();
}

/* ------------------------------------------------------------------ */
/* Output pattern engine                                              */
/* ------------------------------------------------------------------ */
static void test_output_engine(void)
{
    out_plan_t plan;
    uint32_t   idle;
    uint8_t    r, c;

    printf("output pattern engine\n");

    profile_init();
    CHECK_EQ(profile_selected(), PROFILE_ID_LEGACY, "engine starts on LEGACY");

    idle = out_idle_pattern();
    CHECK_EQ(idle, 0x000000UL, "idle word is zero with default polarity");

    /* LEGACY: cell (1,1) drives bit0 (row) and bit10 (column). */
    CHECK_EQ(out_plan_cell(1, 1, &plan), OUT_OK, "LEGACY (1,1) plan");
    CHECK_EQ(plan.pattern, (1UL << 0) | (1UL << 10), "LEGACY (1,1) pattern");
    CHECK_EQ(plan.bit_a, 0, "LEGACY (1,1) row bit");
    CHECK_EQ(plan.bit_b, 10, "LEGACY (1,1) col bit");
    CHECK_EQ(plan.verified, 0, "(1,1) uses unmeasured channels");

    CHECK_EQ(out_plan_cell(10, 10, &plan), OUT_OK, "LEGACY (10,10) plan");
    CHECK_EQ(plan.pattern, (1UL << 9) | (1UL << 19), "LEGACY (10,10) pattern");

    /* Out-of-range coordinates are refused, never clamped. */
    CHECK_EQ(out_plan_cell(0, 1, &plan), OUT_ERR_RANGE, "(0,1) refused");
    CHECK_EQ(out_plan_cell(11, 1, &plan), OUT_ERR_RANGE, "(11,1) refused");

    /* CABINET: (1,1) -> 5pin line0 (bit0) + 8pin line0 (bit8) */
    CHECK_EQ(profile_select(PROFILE_ID_PAIR), PROFILE_RES_OK, "select P02");
    CHECK_EQ(out_plan_cell(1, 1, &plan), OUT_OK, "P02 (1,1) plan");
    CHECK_EQ(plan.pattern, (1UL << 0) | (1UL << 8), "P02 (1,1) pattern");
    CHECK_EQ(plan.bit_a, 0, "P02 (1,1) 5pin bit");
    CHECK_EQ(plan.bit_b, 8, "P02 (1,1) 8pin bit");

    /* (10,4) -> group 4 (bit4) + position 7 (bit15) */
    CHECK_EQ(out_plan_cell(10, 4, &plan), OUT_OK, "P02 (10,4) plan");
    CHECK_EQ(plan.pattern, (1UL << 4) | (1UL << 15), "P02 (10,4) pattern");

    /* ---- single-intersection exclusivity over all 40 cells ---- */
    for (r = 1; r <= BOARD_CABINET_ROWS; r++) {
        for (c = 1; c <= BOARD_CABINET_COLS; c++) {
            uint8_t bits = 0;
            uint8_t b;
            CHECK_EQ(out_plan_cell(r, c, &plan), OUT_OK, "P02 cell plans");
            for (b = 0; b < BOARD_595_BIT_COUNT; b++) {
                if (plan.pattern & ((uint32_t)1UL << b))
                    bits++;
            }
            CHECK_EQ(bits, 2, "P02 cell energises exactly 2 bits");
            CHECK_EQ(out_pattern_is_multi(plan.pattern), 0,
                     "P02 cell is not multi-intersection");
        }
    }

    /* ---- polarity: an active-low channel must idle HIGH and energise LOW */
    drv_set_active_level(0, 0);          /* bit 0 energises on LOW */
    idle = out_idle_pattern();
    CHECK_EQ(idle, 1UL << 0, "idle word has the active-low bit HIGH");
    CHECK_EQ(out_plan_cell(1, 1, &plan), OUT_OK, "P02 (1,1) with active-low");
    CHECK_EQ((plan.pattern >> 0) & 1UL, 0,
             "active-low bit 0 is LOW while energised");
    CHECK_EQ((plan.pattern >> 8) & 1UL, 1,
             "active-high bit 8 is HIGH while energised");
    CHECK_EQ((plan.pattern >> 1) & 1UL, 0,
             "unused active-high channel sits LOW (idle)");
    drv_set_active_level(0, 1);
    CHECK_EQ(out_idle_pattern(), 0x000000UL, "polarity restored");

    /* A pattern that energises three channels must be rejected. */
    CHECK_EQ(out_pattern_is_multi((1UL << 0) | (1UL << 1) | (1UL << 2)), 1,
             "three active bits detected as multi");
    CHECK_EQ(out_pattern_is_multi((1UL << 0) | (1UL << 1)), 0,
             "two active bits are acceptable");

    /* ---- raw patterns are a P00-only facility ---- */
    CHECK_EQ(out_plan_raw(1UL << 5, &plan), OUT_ERR_PROFILE,
             "raw pattern refused on a cabinet profile");
    CHECK_EQ(profile_select(PROFILE_ID_RAW24), PROFILE_RES_OK, "select P00");
    CHECK_EQ(out_plan_raw(1UL << 5, &plan), OUT_OK, "raw single bit accepted");
    CHECK_EQ(plan.pattern, 1UL << 5, "raw pattern preserved");
    CHECK_EQ(out_plan_raw((1UL << 0) | (1UL << 1), &plan), OUT_OK,
             "raw two bits accepted");
    CHECK_EQ(out_plan_raw((1UL << 0) | (1UL << 1) | (1UL << 2), &plan),
             OUT_ERR_MULTI, "raw three bits refused");
    CHECK_EQ(out_plan_raw(0x01000000UL, &plan), OUT_ERR_MULTI,
             "raw pattern with bit24 set refused");

    profile_init();
}

/* ------------------------------------------------------------------ */
/* CUSTOM profile: run-time programming and conflict detection         */
/* ------------------------------------------------------------------ */
static void test_custom_profile(void)
{
    uint8_t i, r, c;
    out_plan_t plan;

    printf("custom profile\n");

    profile_init();
    drv_polarity_reset();

    /* Program a complete, conflict-free CUSTOM table: the same arrangement
     * as P02, expressed explicitly. */
    for (i = 0; i < ADDR_CUSTOM_CELLS; i++) {
        uint8_t group = (uint8_t)(i / 8);      /* 5 groups of 8      */
        uint8_t pos   = (uint8_t)(i % 8);      /* 8 positions        */
        CHECK_EQ(addr_custom_set(i, ADDR_CONN_5PIN, group,
                                 ADDR_CONN_8PIN, pos), ADDR_OK,
                 "custom cell programmed");
    }
    CHECK_EQ(addr_custom_defined(), ADDR_CUSTOM_CELLS, "all 40 defined");
    CHECK_EQ(addr_custom_complete(), 1, "custom table is complete");

    CHECK_EQ(profile_select(PROFILE_ID_CUSTOM), PROFILE_RES_OK,
             "complete CUSTOM is selectable");
    CHECK(profile_is_valid(), "complete CUSTOM is valid");
    CHECK_EQ(addr_resolve(1, 1, &(addr_slot_t){0}), ADDR_OK,
             "custom (1,1) resolves");

    /* (1,1) is cell 0 -> group 0, position 0 */
    CHECK_EQ(out_plan_cell(1, 1, &plan), OUT_OK, "custom (1,1) plan");
    CHECK_EQ(plan.pattern, (1UL << 0) | (1UL << 8), "custom (1,1) pattern");

    /* A conflicting assignment must be refused: cell 1 would resolve to the
     * same intersection as cell 0. */
    CHECK_EQ(addr_custom_set(1, ADDR_CONN_5PIN, 0, ADDR_CONN_8PIN, 0),
             ADDR_ERR_CONFLICT, "duplicate intersection refused");

    /* The reverse axis order is the SAME intersection, so it must also be
     * refused. */
    CHECK_EQ(addr_custom_set(1, ADDR_CONN_8PIN, 0, ADDR_CONN_5PIN, 0),
             ADDR_ERR_CONFLICT, "same intersection with axes swapped refused");

    /* A line onto itself is not an intersection. */
    CHECK_EQ(addr_custom_set(1, ADDR_CONN_8PIN, 3, ADDR_CONN_8PIN, 3),
             ADDR_ERR_CONFLICT, "same wire on both axes refused");

    /* Out-of-capacity lines are refused. */
    CHECK_EQ(addr_custom_set(1, ADDR_CONN_5PIN, 5, ADDR_CONN_8PIN, 0),
             ADDR_ERR_RANGE, "5pin line 5 refused");
    CHECK_EQ(addr_custom_set(1, ADDR_CONN_8PIN, 8, ADDR_CONN_5PIN, 0),
             ADDR_ERR_RANGE, "8pin line 8 refused");
    CHECK_EQ(addr_custom_set(1, ADDR_CONN_NONE, 0, ADDR_CONN_8PIN, 0),
             ADDR_ERR_UNSUPPORTED, "unknown connector refused");
    CHECK_EQ(addr_custom_set(ADDR_CUSTOM_CELLS, ADDR_CONN_5PIN, 0,
                             ADDR_CONN_8PIN, 1),
             ADDR_ERR_RANGE, "cell index 40 refused");

    /* Gaps must separate P02 and P03, so an undefined cell is reported
     * rather than silently resolving to something. */
    addr_custom_reset();
    CHECK_EQ(addr_custom_defined(), 0, "reset clears the table");
    CHECK_EQ(addr_resolve(1, 1, &(addr_slot_t){0}), ADDR_ERR_UNDEFINED,
             "undefined custom cell reported");
    CHECK_EQ(addr_custom_complete(), 0, "empty table is incomplete");

    /* Rebuild the P02-shaped table for the remaining checks so later tests
     * see a clean state. */
    profile_init();
    drv_polarity_reset();
    (void)r; (void)c;
}

/* ------------------------------------------------------------------ */
/* Protocol: new registers, profile selection, cell command            */
/* ------------------------------------------------------------------ */
static void test_protocol_profile(void)
{
    uint8_t req[40];
    uint8_t rsp[64];
    uint8_t n, r;

    printf("protocol: profile extension\n");

    profile_init();
    drv_polarity_reset();
    stubs_reset();
    modbus_init(0x01);
    safety_set_idle_pattern(out_idle_pattern());

    /* ---- the profile block is readable ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x14};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[0], 0x01, "profile read address");
        CHECK_EQ(rsp[1], 0x03, "profile read function");
        CHECK_EQ(rsp[2], 40, "profile read byte count (20 regs)");
        CHECK_EQ(r, 45, "profile read reply length");
        CHECK_EQ(rsp[r - 2] | (rsp[r - 1] << 8), modbus_crc16(rsp, r - 2),
                 "profile read CRC");
        /* 0x000D profile id, 0x000E table version, 0x000F valid */
        CHECK_EQ((rsp[3 + 0x0D * 2] << 8) | rsp[4 + 0x0D * 2],
                 PROFILE_ID_LEGACY, "REG_PROFILE_ID = LEGACY");
        CHECK_EQ((rsp[3 + 0x0E * 2] << 8) | rsp[4 + 0x0E * 2],
                 PROFILE_TABLE_VERSION, "REG_PROFILE_VERSION");
        CHECK_EQ((rsp[3 + 0x0F * 2] << 8) | rsp[4 + 0x0F * 2], 1,
                 "REG_PROFILE_VALID = 1");
        /* 0x0010 capability */
        CHECK(((rsp[3 + 0x10 * 2] << 8) | rsp[4 + 0x10 * 2]) != 0,
              "REG_CAPABILITY is non-zero");
        /* 0x0011/0x0012 active-profile dimensions */
        CHECK_EQ((rsp[3 + 0x11 * 2] << 8) | rsp[4 + 0x11 * 2], 10,
                 "REG_PROFILE_ROWS");
        CHECK_EQ((rsp[3 + 0x12 * 2] << 8) | rsp[4 + 0x12 * 2], 10,
                 "REG_PROFILE_COLS (LEGACY = 10)");
        /* 0x0013 checksum */
        CHECK(((rsp[3 + 0x13 * 2] << 8) | rsp[4 + 0x13 * 2]) != 0,
              "REG_PROFILE_CHECKSUM is non-zero");
    }

    /* ---- select P02 via FC06 ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x04, 0x00,
                                      PROFILE_ID_PAIR};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "profile select echo length");
        CHECK_EQ(profile_selected(), PROFILE_ID_PAIR, "P02 selected over RS485");
    }

    /* ---- reading it back shows 10 x 4 now ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x03, 0x00, 0x11, 0x00, 0x02};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ((rsp[3] << 8) | rsp[4], 10, "active profile rows = 10");
        CHECK_EQ((rsp[5] << 8) | rsp[6], 4, "active profile cols = 4");
    }

    /* ---- an illegal profile id is refused ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x04, 0x00, 0x7F};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "illegal profile exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "illegal profile code");
        CHECK_EQ(profile_selected(), PROFILE_ID_PAIR,
                 "illegal select leaves the profile unchanged");
    }

    /* ---- a physical coordinate now resolves through P02 ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x01, 0x01, 0x01};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        safety_set_idle_pattern(out_idle_pattern());
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "P02 rowcol reply length");
        CHECK_EQ(stubs_last_pattern(), (1UL << 0) | (1UL << 8),
                 "P02 (1,1) drives bit0 + bit8");
    }

    /* ---- the same coordinate means something else under LEGACY ---- */
    {
        static const uint8_t sel[] = {0x01, 0x06, 0x01, 0x04, 0x00,
                                      PROFILE_ID_LEGACY};
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x01, 0x01, 0x01};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, sel, sizeof sel);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(profile_selected(), PROFILE_ID_LEGACY, "back to LEGACY");
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(stubs_last_pattern(), (1UL << 0) | (1UL << 10),
                 "LEGACY (1,1) drives bit0 + bit10");
    }

    /* ---- atomic select+execute (0x0105) ---- */
    {
        /* qty=3 -> [profile_id, row, col]; each register is 2 bytes. */
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x05, 0x00, 0x03,
                                      0x06,
                                      0x00, PROFILE_ID_PAIR,   /* profile */
                                      0x00, 0x01,              /* row     */
                                      0x00, 0x01};             /* col     */
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        safety_set_idle_pattern(out_idle_pattern());
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "atomic execute reply length");
        CHECK_EQ(profile_selected(), PROFILE_ID_PAIR,
                 "atomic execute selected P02");
        CHECK_EQ(stubs_last_pattern(), (1UL << 0) | (1UL << 8),
                 "atomic execute drove the P02 pattern");
    }

    /* ---- atomic execute with an explicit pulse ---- */
    {
        /* qty=4 -> [profile_id, row, col, pulse_ms] */
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x05, 0x00, 0x04,
                                      0x08,
                                      0x00, PROFILE_ID_COLUMN, /* profile */
                                      0x00, 0x02,              /* row     */
                                      0x00, 0x01,              /* col     */
                                      0x01, 0xC2};             /* 450 ms  */
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "atomic execute+pulse reply length");
        CHECK_EQ(profile_selected(), PROFILE_ID_COLUMN, "P03 selected");
        CHECK_EQ(stubs_last_pulse(), 450, "explicit 450 ms honoured");
    }

    /* ---- atomic execute on a bad profile id ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x05, 0x00, 0x03,
                                      0x06,
                                      0x00, 0x7F,              /* bad id  */
                                      0x00, 0x01,
                                      0x00, 0x01};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "atomic bad profile exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "atomic bad profile code");
    }

    /* ---- profile switching is refused while busy ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x04, 0x00,
                                      PROFILE_ID_PAIR};
        stubs_set_state(LOCK_STATE_UNLOCKING);
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "busy profile switch function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "busy profile switch code");
        stubs_set_state(LOCK_STATE_IDLE);
    }

    /* ---- CUSTOM is refused while incomplete ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x04, 0x00,
                                      PROFILE_ID_CUSTOM};
        profile_init();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "incomplete custom exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_FAILURE,
                 "incomplete custom exception code");
    }

    /* ---- ESTOP still works from any profile ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x02, 0x00, 0x01};
        profile_init();
        stubs_set_state(LOCK_STATE_UNLOCKING);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "estop echo length");
        CHECK_EQ(stubs_estop_calls(), 1, "estop executed");
        CHECK_EQ(stubs_state(), LOCK_STATE_IDLE, "estop resets to IDLE");
    }

    profile_init();
    drv_polarity_reset();
    safety_set_idle_pattern(out_idle_pattern());
}

/* ------------------------------------------------------------------ */
/* Protocol: per-channel polarity over RS485                          */
/* ------------------------------------------------------------------ */
static void test_protocol_polarity(void)
{
    uint8_t req[40];
    uint8_t rsp[64];
    uint8_t n, r;

    printf("protocol: polarity configuration\n");

    profile_init();
    drv_polarity_reset();
    stubs_reset();
    modbus_init(0x01);
    safety_set_idle_pattern(out_idle_pattern());

    CHECK_EQ(out_idle_pattern(), 0x000000UL, "default idle word is zero");

    /* ---- set bit 3 active-low ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x06, 0x00, 0x02,
                                      0x04, 0x00, 0x03, 0x00, 0x00};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "polarity write reply length");
        CHECK_EQ(drv_active_level(3), 0, "bit 3 is now active-low");
        CHECK_EQ(out_idle_pattern(), 1UL << 3, "idle word follows polarity");
    }

    /* ---- a bad bit index is refused ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x06, 0x00, 0x02,
                                      0x04, 0x00, 0x18, 0x00, 0x00};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "bit 24 polarity refused function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "bit 24 polarity code");
    }

    /* ---- a bad level is refused ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x06, 0x00, 0x02,
                                      0x04, 0x00, 0x03, 0x00, 0x02};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "level 2 refused function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "level 2 refused code");
    }

    /* ---- polarity cannot be changed while outputs are live ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x06, 0x00, 0x02,
                                      0x04, 0x00, 0x07, 0x00, 0x00};
        stubs_set_state(LOCK_STATE_UNLOCKING);
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "busy polarity function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "busy polarity code");
        stubs_set_state(LOCK_STATE_IDLE);
    }

    /* ---- restore ---- */
    drv_polarity_reset();
    safety_set_idle_pattern(out_idle_pattern());
    CHECK_EQ(out_idle_pattern(), 0x000000UL, "polarity restored");
}

/* ------------------------------------------------------------------ */
/* Protocol: CUSTOM table programming over RS485                      */
/* ------------------------------------------------------------------ */
static void test_protocol_custom(void)
{
    uint8_t req[40];
    uint8_t rsp[64];
    uint8_t n, r;
    uint8_t i;

    printf("protocol: custom table programming\n");

    profile_init();
    drv_polarity_reset();
    stubs_reset();
    modbus_init(0x01);
    safety_set_idle_pattern(out_idle_pattern());

    /* FC10 qty=5: [cell, connA, lineA, connB, lineB] */
    for (i = 0; i < ADDR_CUSTOM_CELLS; i++) {
        uint8_t group = (uint8_t)(i / 8);
        uint8_t pos   = (uint8_t)(i % 8);
        uint8_t pdu[17];
        pdu[0] = 0x01; pdu[1] = 0x10;
        pdu[2] = 0x01; pdu[3] = 0x07;
        pdu[4] = 0x00; pdu[5] = 0x05;
        pdu[6] = 0x0A;
        pdu[7] = 0x00; pdu[8]  = i;              /* cell  */
        pdu[9] = 0x00; pdu[10] = ADDR_CONN_5PIN; /* connA */
        pdu[11] = 0x00; pdu[12] = group;         /* lineA */
        pdu[13] = 0x00; pdu[14] = ADDR_CONN_8PIN;/* connB */
        pdu[15] = 0x00; pdu[16] = pos;           /* lineB */
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "custom set reply length");
    }
    CHECK_EQ(addr_custom_defined(), ADDR_CUSTOM_CELLS, "40 cells programmed");
    CHECK_EQ(profile_select(PROFILE_ID_CUSTOM), PROFILE_RES_OK,
             "CUSTOM becomes selectable once complete");

    /* A conflicting cell is refused with a device-failure exception. */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x07, 0x00, 0x05,
                                      0x0A, 0x00, 0x01, 0x00, 0x01,
                                      0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "custom conflict exception function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_FAILURE, "custom conflict code");
    }

    profile_init();
    drv_polarity_reset();
    safety_set_idle_pattern(out_idle_pattern());
}

/* ------------------------------------------------------------------ */
/* Protocol: raw 24-bit pattern is P00-only                           */
/* ------------------------------------------------------------------ */
static void test_protocol_raw(void)
{
    uint8_t req[40];
    uint8_t rsp[64];
    uint8_t n, r;

    printf("protocol: raw 24-bit debug pattern\n");

    profile_init();
    drv_polarity_reset();
    stubs_reset();
    modbus_init(0x01);
    safety_set_idle_pattern(out_idle_pattern());

    /* On LEGACY the raw command must be refused. */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x08, 0x00, 0x02,
                                      0x04, 0x00, 0x00, 0x04, 0x00};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "raw on LEGACY refused function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_FAILURE, "raw on LEGACY code");
        CHECK_EQ(stubs_last_pattern(), 0, "nothing driven");
    }

    /* On RAW24 a single bit is accepted. */
    {
        static const uint8_t sel[] = {0x01, 0x06, 0x01, 0x04, 0x00,
                                      PROFILE_ID_RAW24};
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x08, 0x00, 0x02,
                                      0x04, 0x00, 0x00, 0x04, 0x00};
        n = make_frame(req, sel, sizeof sel);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(profile_selected(), PROFILE_ID_RAW24, "P00 selected");
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "raw reply length");
        CHECK_EQ(stubs_last_pattern(), 1UL << 10, "raw bit 10 driven");
        CHECK_EQ(stubs_last_pulse(), BOARD_JOG_PULSE_MS,
                 "raw uses the fixed jog pulse");
    }

    /* Three bits must be refused even on RAW24: the single-intersection
     * rule cannot be bypassed by an arbitrary mask. */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x08, 0x00, 0x02,
                                      0x04, 0x00, 0x07, 0x00, 0x00};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "raw three bits refused function");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "raw three bits code");
        CHECK_EQ(stubs_last_pattern(), 0, "three bits drove nothing");
    }

    profile_init();
    drv_polarity_reset();
    safety_set_idle_pattern(out_idle_pattern());
}

/* ------------------------------------------------------------------ */
/* Protocol: busy / cooldown behaviour across profiles                */
/* ------------------------------------------------------------------ */
static void test_protocol_busy(void)
{
    uint8_t req[40];
    uint8_t rsp[64];
    uint8_t n, r;

    printf("protocol: busy and cooldown\n");

    profile_init();
    drv_polarity_reset();
    stubs_reset();
    modbus_init(0x01);
    safety_set_idle_pattern(out_idle_pattern());

    /* ---- a second unlock during a pulse is BUSY ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x01, 0x01, 0x01};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "first unlock accepted");
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "second unlock busy function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "second unlock busy code");
    }

    /* ---- a request during cooldown is BUSY ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x01, 0x01, 0x02};
        stubs_set_state(LOCK_STATE_COOLING);
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "cooldown busy function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "cooldown busy code");
    }

    /* ---- a coordinate outside the ACTIVE profile is a range error ---- */
    {
        static const uint8_t sel[] = {0x01, 0x06, 0x01, 0x04, 0x00,
                                      PROFILE_ID_PAIR};
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x01, 0x01, 0x05};
        stubs_set_state(LOCK_STATE_IDLE);
        n = make_frame(req, sel, sizeof sel);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(profile_selected(), PROFILE_ID_PAIR, "P02 for range test");
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "col 5 in a 4-column profile refused");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "range error code");
        CHECK_EQ(stubs_last_pattern(), 0, "range error drove nothing");
    }

    /* ---- a cell index outside the profile is refused ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x00, 0x00, 0x29};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "cell 41 in a 40-cell profile refused");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "cell 41 range code");
    }

    profile_init();
    drv_polarity_reset();
    safety_set_idle_pattern(out_idle_pattern());
}

/* ------------------------------------------------------------------ */
/* Legacy protocol regression: identical behaviour under the default  */
/* ------------------------------------------------------------------ */
static void test_legacy_compatibility(void)
{
    uint8_t req[40];
    uint8_t rsp[64];
    uint8_t n, r;

    printf("legacy v1.0.1 compatibility\n");

    profile_init();
    drv_polarity_reset();
    modbus_init(0x01);
    safety_set_idle_pattern(out_idle_pattern());

    /* The classic 37-byte status reply must still be 37 bytes when only the
     * first 16 registers are read, and the legacy fields must be unchanged. */
    {
        static const uint8_t pdu[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x10};
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 37, "legacy 16-register reply is still 37 bytes");
        CHECK_EQ((rsp[3 + 4 * 2] << 8) | rsp[4 + 4 * 2], BOARD_FW_VERSION,
                 "FW_VERSION unchanged");
        CHECK_EQ((rsp[3 + 6 * 2] << 8) | rsp[4 + 6 * 2], 10, "ROWS unchanged");
        CHECK_EQ((rsp[3 + 7 * 2] << 8) | rsp[4 + 7 * 2], 10, "COLS unchanged");
        CHECK_EQ((rsp[3 + 0x0C * 2] << 8) | rsp[4 + 0x0C * 2], 1,
                 "MAP_VALID unchanged");
    }

    /* CMD_CELL 1 must still drive bit0 + bit10 on a fresh board. */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x00, 0x00, 0x01};
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "legacy cell 1 echo");
        CHECK_EQ(stubs_last_pattern(), (1UL << 0) | (1UL << 10),
                 "legacy cell 1 pattern");
        CHECK_EQ(stubs_last_pulse(), 300, "legacy default pulse 300 ms");
    }

    /* CMD_CELL 100 must still drive bit9 + bit19. */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x00, 0x00, 0x64};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(stubs_last_pattern(), (1UL << 9) | (1UL << 19),
                 "legacy cell 100 pattern");
    }

    /* Jog is unchanged and still bypasses the profile tables. */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x03, 0x00, 0x0A};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(stubs_last_pattern(), 1UL << 10, "legacy jog bit 10");
        CHECK_EQ(stubs_last_pulse(), 200, "legacy jog pulse 200 ms");
    }

    profile_init();
    drv_polarity_reset();
    safety_set_idle_pattern(out_idle_pattern());
}

/* ------------------------------------------------------------------ */
/* RAW24 diagnostic mode: literal 24-bit word + bounded hold          */
/* ------------------------------------------------------------------ */
static void test_raw24_core(void)
{
    out_plan_t plan;

    printf("raw24 core\n");

    profile_init();
    drv_polarity_reset();
    stubs_reset();
    raw24_init();
    safety_set_idle_pattern(out_idle_pattern());

    CHECK_EQ(raw24_active(), 0, "starts inactive");
    CHECK_EQ(raw24_hold_default_ms(), BOARD_RAW24_HOLD_DEFAULT_MS,
             "default hold is the configured value");
    CHECK_EQ(raw24_hold_max_ms(), BOARD_RAW24_HOLD_MAX_MS, "hold ceiling");

    /* ---- a literal mask reaches the chain unchanged ----
     * This is the whole point of RAW24: no resolver, no polarity table. */
    CHECK_EQ(raw24_apply(0x000001UL, 0), RAW24_OK, "apply bit0");
    CHECK_EQ(raw24_active(), 1, "active after apply");
    CHECK_EQ(stubs_chain_word(), 0x000001UL, "chain holds the literal mask");
    CHECK_EQ(raw24_mask(), 0x000001UL, "mask readback");
    CHECK_EQ(raw24_remain_ms(), BOARD_RAW24_HOLD_DEFAULT_MS, "hold armed");

    /* A second apply while holding must be refused. */
    CHECK_EQ(raw24_apply(0x000002UL, 0), RAW24_ERR_BUSY, "second apply busy");

    /* ---- release: /OE is cut first, then the idle word is relatched ----
     * Deliberately NOT asserting "outputs stay disabled": the release path
     * ends by relatching the idle word with /OE re-enabled, exactly like the
     * unlock cut.  What must hold is that the host's raw word is gone. */
    raw24_release();
    CHECK_EQ(raw24_active(), 0, "inactive after release");
    CHECK_EQ(stubs_chain_word(), out_idle_pattern(),
             "release restored the idle word");
    CHECK_EQ(raw24_mask(), 0, "mask cleared");
    CHECK_EQ(raw24_remain_ms(), 0, "countdown cleared");

    /* ---- mask bits above 23 are rejected, not masked away ---- */
    CHECK_EQ(raw24_apply(0x01000000UL, 0), RAW24_ERR_MASK, "bit24 rejected");
    CHECK_EQ(raw24_active(), 0, "rejected mask left it inactive");

    /* ---- hold envelope ---- */
    CHECK_EQ(raw24_apply(0x1UL, RAW24_HOLD_MAX_MS + 1), RAW24_ERR_HOLD,
             "hold above ceiling rejected");
    CHECK_EQ(raw24_apply(0x1UL, RAW24_HOLD_MIN_MS - 1), RAW24_ERR_HOLD,
             "hold below floor rejected");
    CHECK_EQ(raw24_apply(0x1UL, RAW24_HOLD_MAX_MS), RAW24_OK,
             "hold at the ceiling accepted");
    raw24_release();

    /* ---- mutual exclusion with the business output path ---- */
    stubs_set_state(LOCK_STATE_UNLOCKING);
    CHECK_EQ(raw24_apply(0x1UL, 0), RAW24_ERR_BUSY, "refused while unlocking");
    stubs_set_state(LOCK_STATE_COOLING);
    CHECK_EQ(raw24_apply(0x1UL, 0), RAW24_ERR_BUSY, "refused while cooling");
    stubs_set_state(LOCK_STATE_IDLE);

    /* ---- a RAW24 hold blocks business drives ---- */
    CHECK_EQ(raw24_apply(0x000100UL, 0), RAW24_OK, "hold bit8");
    CHECK_EQ(out_business_locked(), 1, "business path sees the lock");
    CHECK_EQ(out_plan_cell(1, 1, &plan), OUT_ERR_BUSY,
             "cell plan refused while holding");
    CHECK_EQ(out_plan_raw(0x1UL, &plan), OUT_ERR_BUSY,
             "raw business plan refused while holding");
    raw24_release();
    CHECK_EQ(out_business_locked(), 0, "lock cleared after release");

    /* ---- countdown expiry cuts the outputs from the tick ---- */
    {
        uint32_t before = stubs_write_count();
        uint16_t hold = RAW24_HOLD_MIN_MS;
        stubs_set_state(LOCK_STATE_IDLE);
        CHECK_EQ(raw24_apply(0xFFUL, hold), RAW24_OK, "hold at the floor");
        CHECK_EQ(raw24_remain_ms(), hold, "floor hold armed");
        raw24_tick();
        CHECK_EQ(raw24_remain_ms(), hold - 1, "tick decrements");
        CHECK_EQ(raw24_active(), 1, "still active mid-hold");
        while (raw24_remain_ms() > 1)
            raw24_tick();
        CHECK_EQ(raw24_active(), 1, "still active one tick before expiry");
        raw24_tick();
        CHECK_EQ(raw24_active(), 0, "expired on the last tick");
        /* The expiry path is the /OE disable only: it must not add a chain
         * write (the main-loop refresh relatches the idle word later). */
        CHECK_EQ(stubs_write_count(), before + 1,
                 "expiry cut via /OE without an extra latch");
    }

    raw24_init();
}

/* ------------------------------------------------------------------ */
static void test_protocol_raw24(void)
{
    uint8_t req[40];
    uint8_t rsp[64];
    uint8_t n, r;

    printf("protocol: raw24\n");

    profile_init();
    drv_polarity_reset();
    stubs_reset();
    modbus_init(0x01);
    raw24_init();
    safety_set_idle_pattern(out_idle_pattern());

    /* ---- apply a full 24-bit mask with an explicit hold ----
     * FC10 0x0109 qty=3: [mask_hi, mask_lo, hold_ms] */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                      0x06,
                                      0x00, 0x02,        /* mask_hi -> bit17 */
                                      0x04, 0x00,        /* mask_lo         */
                                      0x03, 0xE8};       /* 1000 ms         */
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "raw24 apply reply length");
        CHECK_EQ(raw24_active(), 1, "protocol started a hold");
        CHECK_EQ(stubs_chain_word(), 0x00020400UL, "literal mask on the chain");
        CHECK_EQ(raw24_remain_ms(), 1000, "hold honoured");
    }

    /* ---- status registers read back ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x03, 0x00, 0x14, 0x00, 0x05};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[2], 10, "raw24 block is 5 registers");
        CHECK_EQ((rsp[3] << 8) | rsp[4], 1, "REG_RAW_ACTIVE = 1");
        CHECK_EQ((rsp[5] << 8) | rsp[6], 0x0002, "REG_RAW_MASK_HI");
        CHECK_EQ((rsp[7] << 8) | rsp[8], 0x0400, "REG_RAW_MASK_LO");
        CHECK_EQ((rsp[9] << 8) | rsp[10], 1000, "REG_RAW_REMAIN_MS");
        CHECK_EQ((rsp[11] << 8) | rsp[12], BOARD_RAW24_HOLD_MAX_MS,
                 "REG_RAW_HOLD_MAX_MS");
    }

    /* ---- business commands are refused while holding ---- */
    {
        static const uint8_t rowcol[] = {0x01, 0x06, 0x01, 0x01, 0x01, 0x01};
        static const uint8_t jog1[] = {0x01, 0x06, 0x01, 0x03, 0x00, 0x0A};
        static const uint8_t sel[] = {0x01, 0x06, 0x01, 0x04, 0x00, 0x02};
        stubs_set_state(LOCK_STATE_IDLE);

        n = make_frame(req, rowcol, sizeof rowcol);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "rowcol busy while holding");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "rowcol busy code");

        n = make_frame(req, jog1, sizeof jog1);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "jog busy while holding");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "jog busy code");

        n = make_frame(req, sel, sizeof sel);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "profile select busy while holding");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "profile select busy code");

        /* The held word must have survived all three refusals. */
        CHECK_EQ(raw24_active(), 1, "hold survived the refusals");
        CHECK_EQ(stubs_chain_word(), 0x00020400UL, "chain word unchanged");
    }

    /* ---- explicit release (FC06 0x010A) ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x0A, 0x00, 0x01};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "release echo length");
        CHECK_EQ(raw24_active(), 0, "released");
        CHECK_EQ(stubs_chain_word(), out_idle_pattern(),
                 "release restored the idle word");
    }

    /* ---- ESTOP also clears a RAW24 hold ---- */
    {
        static const uint8_t apply[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                        0x06, 0x00, 0x00, 0xFF, 0xFF,
                                        0x13, 0x88};
        static const uint8_t estop[] = {0x01, 0x06, 0x01, 0x02, 0x00, 0x01};
        stubs_reset();
        n = make_frame(req, apply, sizeof apply);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(raw24_active(), 1, "hold started before estop");
        stubs_reset();
        n = make_frame(req, estop, sizeof estop);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "estop echo length");
        CHECK_EQ(raw24_active(), 0, "estop cleared the raw24 hold");
        CHECK_EQ(stubs_estop_calls(), 1, "estop executed");
    }

    /* ---- invalid hold and invalid mask are refused ---- */
    {
        static const uint8_t bad_hold[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                           0x06, 0x00, 0x00, 0x00, 0x01,
                                           0x13, 0x89};   /* 5001 ms */
        static const uint8_t bad_mask[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                           0x06, 0x01, 0x00, 0x00, 0x00,
                                           0x03, 0xE8};   /* bit24 set */
        raw24_init();
        n = make_frame(req, bad_hold, sizeof bad_hold);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "over-long hold refused");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "over-long hold code");

        n = make_frame(req, bad_mask, sizeof bad_mask);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "bit24 mask refused");
        CHECK_EQ(rsp[2], MODBUS_EX_ILLEGAL_VALUE, "bit24 mask code");
        CHECK_EQ(raw24_active(), 0, "neither refusal started a hold");
    }

    /* ---- wrong qty is refused ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x02,
                                      0x04, 0x00, 0x00, 0x00, 0x01};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "raw24 qty=2 refused");
    }

    /* ---- default hold when hold_ms is 0 ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x09, 0x00, 0x03,
                                      0x06, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00};
        raw24_init();
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "default-hold apply accepted");
        CHECK_EQ(raw24_remain_ms(), BOARD_RAW24_HOLD_DEFAULT_MS,
                 "hold_ms=0 selected the default");
        raw24_release();
    }

    raw24_init();
}

/* ------------------------------------------------------------------ */
/* RAW24 must not disturb the shipped business behaviour              */
/* ------------------------------------------------------------------ */
static void test_raw24_business_compat(void)
{
    uint8_t req[40];
    uint8_t rsp[64];
    uint8_t n, r;

    printf("raw24/business coexistence\n");

    profile_init();
    drv_polarity_reset();
    stubs_reset();
    modbus_init(0x01);
    raw24_init();
    safety_set_idle_pattern(out_idle_pattern());

    /* Business cell command works normally when RAW24 is idle. */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x00, 0x00, 0x01};
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "business cell accepted when raw24 idle");
        CHECK_EQ(stubs_last_pattern(), (1UL << 0) | (1UL << 10),
                 "legacy cell 1 pattern unchanged");
    }

    /* The idle refresh is allowed when RAW24 is idle and suppressed while a
     * RAW24 word is held.  This is what stops the 500 ms refresh from
     * overwriting a diagnostic mask mid-measurement. */
    stubs_set_state(LOCK_STATE_IDLE);
    raw24_init();
    CHECK_EQ(safety_idle_refresh_permitted(), 1,
             "idle refresh permitted when raw24 idle");
    CHECK_EQ(raw24_apply(0x00FF00UL, 500), RAW24_OK, "hold for refresh test");
    CHECK_EQ(safety_idle_refresh_permitted(), 0,
             "idle refresh suppressed while holding");
    raw24_release();
    CHECK_EQ(safety_idle_refresh_permitted(), 1,
             "idle refresh restored after release");

    /* A reset (modelled by re-init) drops any hold. */
    stubs_set_state(LOCK_STATE_IDLE);
    CHECK_EQ(raw24_apply(0xFFFFFFUL, RAW24_HOLD_MAX_MS), RAW24_OK,
             "hold before reset");
    CHECK_EQ(raw24_active(), 1, "hold is live before reset");
    raw24_init();
    CHECK_EQ(raw24_active(), 0, "re-init drops the hold");
    CHECK_EQ(raw24_remain_ms(), 0, "re-init clears the countdown");

    stubs_set_state(LOCK_STATE_IDLE);
    raw24_init();
}

/* ------------------------------------------------------------------ */
/* Configuration mutex during a RAW24 hold (v1.2.2)                    */
/*                                                                    */
/* Each case asserts BOTH the exception code AND that no state changed. */
/* A rejected request with a side effect is the exact bug this suite   */
/* exists to prevent, so checking only the reply would be useless.     */
/* ------------------------------------------------------------------ */
static void test_raw24_config_mutex(void)
{
    uint8_t req[40];
    uint8_t rsp[64];
    uint8_t n, r;
    profile_info_t before, after;
    uint16_t cs_before;
    uint8_t  level_before, level_after;

    printf("raw24 configuration mutex\n");

    profile_init();
    drv_polarity_reset();
    stubs_reset();
    modbus_init(0x01);
    raw24_init();
    safety_set_idle_pattern(out_idle_pattern());

    /* ---- 1. FC10 PROFILE_EXECUTE must not change the profile ---- */
    stubs_set_state(LOCK_STATE_IDLE);
    CHECK_EQ(raw24_apply(0x000400UL, 2000), RAW24_OK, "hold for mutex test");
    profile_describe(&before);
    cs_before = before.checksum;

    {
        /* qty=3: [P02, row 1, col 1] */
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x05, 0x00, 0x03,
                                      0x06, 0x00, PROFILE_ID_PAIR,
                                      0x00, 0x01, 0x00, 0x01};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "FC10 execute busy function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "FC10 execute busy code");
        CHECK_EQ(profile_selected(), PROFILE_ID_LEGACY,
                 "FC10 execute did NOT change the profile");
        profile_describe(&after);
        CHECK_EQ(after.checksum, cs_before,
                 "FC10 execute left the mapping checksum unchanged");
        CHECK_EQ(stubs_last_pattern(), 0, "FC10 execute drove nothing");
    }

    /* ---- 2. FC10 POLARITY must not change the polarity table ---- */
    level_before = drv_active_level(3);
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x06, 0x00, 0x02,
                                      0x04, 0x00, 0x03, 0x00, 0x00};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "FC10 polarity busy function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "FC10 polarity busy code");
        level_after = drv_active_level(3);
        CHECK_EQ(level_after, level_before,
                 "FC10 polarity did NOT change bit3's level");
        profile_describe(&after);
        CHECK_EQ(after.checksum, cs_before,
                 "FC10 polarity left the mapping checksum unchanged");
    }

    /* ---- 3. FC10 CUSTOM_SET must not change the CUSTOM table ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x07, 0x00, 0x05,
                                      0x0A,
                                      0x00, 0x00,       /* cell 0        */
                                      0x00, 0x01,       /* connA 5-pin   */
                                      0x00, 0x00,       /* lineA 0       */
                                      0x00, 0x00,       /* connB 8-pin   */
                                      0x00, 0x00};      /* lineB 0       */
        uint8_t defined_before = addr_custom_defined();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x90, "FC10 custom busy function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "FC10 custom busy code");
        CHECK_EQ(addr_custom_defined(), defined_before,
                 "FC10 custom did NOT program any cell");
        profile_describe(&after);
        CHECK_EQ(after.checksum, cs_before,
                 "FC10 custom left the mapping checksum unchanged");
    }

    /* ---- 4. the hold survived all three refusals ---- */
    CHECK_EQ(raw24_active(), 1, "hold survived the refused config commands");
    CHECK_EQ(raw24_mask(), 0x000400UL, "held mask unchanged");

    /* ---- 5. FC06 PROFILE_SELECT must also stay refused ---- */
    {
        static const uint8_t pdu[] = {0x01, 0x06, 0x01, 0x04, 0x00,
                                      PROFILE_ID_PAIR};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(rsp[1], 0x86, "FC06 profile select busy function");
        CHECK_EQ(rsp[2], MODBUS_EX_DEVICE_BUSY, "FC06 profile select busy code");
        CHECK_EQ(profile_selected(), PROFILE_ID_LEGACY,
                 "FC06 profile select did NOT change the profile");
    }

    /* ---- 6. after a release the same commands work again ---- */
    raw24_release();
    CHECK_EQ(raw24_active(), 0, "released");
    stubs_set_state(LOCK_STATE_IDLE);
    stubs_reset();

    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x05, 0x00, 0x03,
                                      0x06, 0x00, PROFILE_ID_PAIR,
                                      0x00, 0x01, 0x00, 0x01};
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "FC10 execute accepted after release");
        CHECK_EQ(profile_selected(), PROFILE_ID_PAIR,
                 "profile changed after release");
    }
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x06, 0x00, 0x02,
                                      0x04, 0x00, 0x03, 0x00, 0x00};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "FC10 polarity accepted after release");
        CHECK_EQ(drv_active_level(3), 0, "bit3 became active-low after release");
    }
    {
        static const uint8_t pdu[] = {0x01, 0x10, 0x01, 0x07, 0x00, 0x05,
                                      0x0A,
                                      0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
                                      0x00, 0x00, 0x00, 0x00};
        stubs_set_state(LOCK_STATE_IDLE);
        stubs_reset();
        n = make_frame(req, pdu, sizeof pdu);
        r = modbus_handle(req, n, rsp);
        CHECK_EQ(r, 8, "FC10 custom accepted after release");
        CHECK_EQ(addr_custom_defined(), 1, "custom cell programmed after release");
    }

    /* ---- 7. RAW24 start is still refused while a business pulse runs ---- */
    profile_init();
    drv_polarity_reset();
    stubs_set_state(LOCK_STATE_UNLOCKING);
    CHECK_EQ(raw24_apply(0x1UL, 500), RAW24_ERR_BUSY,
             "raw24 refused during a business pulse");
    stubs_set_state(LOCK_STATE_COOLING);
    CHECK_EQ(raw24_apply(0x1UL, 500), RAW24_ERR_BUSY,
             "raw24 refused during cooldown");
    stubs_set_state(LOCK_STATE_IDLE);

    raw24_init();
    profile_init();
    drv_polarity_reset();
    safety_set_idle_pattern(out_idle_pattern());
}

/* ------------------------------------------------------------------ */
int main(void)
{
    printf("=== ADH814E-V1.0 host unit tests ===\n\n");

    /* Mirror the production start-up: main() calls profile_init() before the
     * protocol layer is reachable, so the selected profile is
     * PROFILE_DEFAULT_ID and its mapping is validated.  Without this the
     * profile would still hold its static-initialisation value (id 0 =
     * RAW24, valid 0) and every cell command would be refused. */
    profile_init();
    raw24_init();
    safety_set_idle_pattern(out_idle_pattern());

    test_config();
    test_crc();
    test_mapping();
    test_protocol();

    /* ---- multi-profile extension ---- */
    test_profile_manager();
    test_profile_switch_guard();
    test_cabinet_mapping();
    test_driver_map();
    test_output_engine();
    test_custom_profile();
    test_protocol_profile();
    test_protocol_polarity();
    test_protocol_custom();
    test_protocol_raw();
    test_protocol_busy();
    test_legacy_compatibility();

    /* ---- RAW24 diagnostic mode (v1.2.0) ---- */
    test_raw24_core();
    test_protocol_raw24();
    test_raw24_business_compat();

    /* ---- configuration mutex hardening (v1.2.2) ---- */
    test_raw24_config_mutex();

    printf("\n%d checks, %d failure(s)\n", g_checks, g_fail);
    if (g_fail == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    return 1;
}
