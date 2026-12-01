/*
 * modbus_slave.h  --  Modbus RTU slave frame handler (protocol only)
 *
 * This module contains no hardware access at all: it consumes a complete
 * request frame in a byte buffer and produces a reply frame in another byte
 * buffer.  That makes the whole protocol unit-testable on a PC.
 *
 * Supported function codes
 *   0x03  Read Holding Registers   -- status / profile query
 *   0x06  Write Single Register    -- unlock / emergency stop / jog / profile
 *   0x10  Write Multiple Registers -- unlock with explicit pulse length etc.
 *
 * Exception codes
 *   0x01  Illegal Function
 *   0x02  Illegal Data Address
 *   0x03  Illegal Data Value
 *   0x04  Slave Device Failure
 *   0x06  Slave Device Busy
 */
#ifndef MODBUS_SLAVE_H
#define MODBUS_SLAVE_H

#include <stdint.h>
#include "board_config.h"

/* ---- Holding-register map (read with FC 0x03) ---- */
#define REG_STATUS          0x0000  /* see REG_STATUS_* bits below          */
#define REG_LAST_RESULT     0x0001
#define REG_REMAIN_MS       0x0002
#define REG_SLAVE_ADDR      0x0003
#define REG_FW_VERSION      0x0004
#define REG_MODEL_CODE      0x0005
#define REG_ROWS            0x0006
#define REG_COLS            0x0007
#define REG_PULSE_MAX       0x0008
#define REG_PULSE_DEFAULT   0x0009
#define REG_COOLDOWN_MS     0x000A
#define REG_UPTIME_S        0x000B
#define REG_MAP_VALID       0x000C
#define REG_PROFILE_ID      0x000D  /* active profile id (0..4)             */
#define REG_PROFILE_VERSION 0x000E  /* profile TABLE version                */
#define REG_PROFILE_VALID   0x000F  /* 1 = active profile mapping is sound  */
#define REG_CAPABILITY      0x0010  /* feature bitmap, see CAP_* below      */
#define REG_PROFILE_ROWS    0x0011  /* rows of the ACTIVE profile           */
#define REG_PROFILE_COLS    0x0012  /* columns of the ACTIVE profile        */
#define REG_PROFILE_CHECKSUM 0x0013 /* mapping digest of the active profile */

/* ---- RAW24 diagnostic block (v1.2.0) ---- */
#define REG_RAW_ACTIVE      0x0014  /* 1 = a RAW24 word is being held        */
#define REG_RAW_MASK_HI     0x0015  /* mask bits 23..16                      */
#define REG_RAW_MASK_LO     0x0016  /* mask bits 15..0                       */
#define REG_RAW_REMAIN_MS   0x0017  /* hold time left, 0 when not holding    */
#define REG_RAW_HOLD_MAX_MS 0x0018  /* hard hold ceiling, for host readback  */

/* 0x0000..0x0018 are readable; a request is rejected if it reaches past
 * REG_READ_COUNT.  0x000D..0x000F used to be documented as "reserved, read as
 * 0"; they now carry the profile block.  A host that reads them from an older
 * firmware still sees 0, which is a legal profile id (RAW24), so the tool must
 * check REG_CAPABILITY rather than infer support from a zero. */
#define REG_READ_COUNT      25      /* 0x0000..0x0018                      */

#define REG_STATUS_STATE_MASK   0x0003
#define REG_STATUS_WDT_RESET    0x0004   /* bit2: last reset was a WDT reset */
#define REG_STATUS_BUSY         0x0008   /* bit3: outputs currently live     */

/* ---- REG_CAPABILITY bits ---- */
#define CAP_PROFILE_SELECT      0x0001
#define CAP_PROFILE_INFO        0x0002
#define CAP_CELL_COMMAND        0x0004
#define CAP_CUSTOM_TABLE        0x0008
#define CAP_POLARITY_CONFIG     0x0010
#define CAP_IDLE_VERIFIED       0x0020   /* downstream safe state proven    */
#define CAP_MEASURED_PROFILE    0x0040   /* a profile is fully measured     */
#define CAP_RAW_PATTERN         0x0080
#define CAP_MAPPING_CHECKSUM    0x0100
#define CAP_TABLE_VERSION       0x0200
#define CAP_RAW24_HOLD          0x0400   /* RAW24 mask+hold mode present    */

/* ---- Command-register map (write with FC 0x06 / 0x10) ---- */
#define CMD_CELL            0x0100  /* FC06: value = cell number           */
                                    /* FC10 qty=2: [cell, pulse_ms]        */
#define CMD_ROWCOL          0x0101  /* FC06: value = (row<<8)|col          */
                                    /* FC10 qty=2/3: [row,col(,pulse_ms)]  */
#define CMD_ESTOP           0x0102  /* any non-zero value -> all outputs off */
#define CMD_JOG             0x0103  /* FC06: value = bit 0..23             */
                                    /* FC10 qty=2: [bitA, bitB]            */
#define CMD_PROFILE_SELECT  0x0104  /* value = profile id 0..4             */
#define CMD_PROFILE_EXECUTE 0x0105  /* value = (row<<8)|col, active profile */
                                    /* FC10 qty=2/3: [row,col(,pulse_ms)]  */
#define CMD_POLARITY        0x0106  /* FC10 qty=2: [bit, active_level]     */
#define CMD_CUSTOM_SET      0x0107  /* FC10 qty=5: [cell,connA,lineA,
                                                      connB,lineB]        */
#define CMD_RAW_PATTERN     0x0108  /* FC10 qty=2: [pattern_hi,pattern_lo] */
                                    /* P00 only -- engineering debug       */
#define CMD_RAW24_APPLY     0x0109  /* FC10 qty=3: [mask_hi,mask_lo,hold_ms]*/
                                    /* bounded hold, RAW24 block           */
#define CMD_RAW24_RELEASE   0x010A  /* FC06: any non-zero -> release now   */
#define CMD_PULSE_DEFAULT   0x0110  /* 100..500 ms                         */

#define MODBUS_EX_ILLEGAL_FUNCTION   0x01
#define MODBUS_EX_ILLEGAL_ADDRESS    0x02
#define MODBUS_EX_ILLEGAL_VALUE      0x03
#define MODBUS_EX_DEVICE_FAILURE     0x04
#define MODBUS_EX_DEVICE_BUSY        0x06

/**
 * Reset the protocol layer (called once at start-up).
 * @param slave_addr the local Modbus address (0x01..0x10)
 */
void modbus_init(uint8_t slave_addr);

/** @return the configured local slave address. */
uint8_t modbus_address(void);

/**
 * Handle one complete, CRC-verified request frame.
 *
 * @param req     request bytes
 * @param req_len request length (>= 4)
 * @param rsp     output buffer, must be at least 40 bytes
 * @return        number of reply bytes to transmit, 0 = stay silent
 *                (broadcast request, or a frame that must be ignored)
 */
uint8_t modbus_handle(const uint8_t *req, uint8_t req_len, uint8_t *rsp);

#endif /* MODBUS_SLAVE_H */
