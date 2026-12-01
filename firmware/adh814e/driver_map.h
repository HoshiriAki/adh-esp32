/*
 * driver_map.h  --  (cabinet line) -> (74HC595 bit, active level)
 *
 * Second half of the mapping stack.  Splitting it out from the addressing
 * algorithm means a re-measured PCB trace changes ONE TABLE here, and no
 * algorithm, protocol or host-tool code at all.
 *
 * PER-CHANNEL POLARITY
 * ---------------------------------------------------------------------------
 * "Polarity" here is the level the shift-register bit must have for that
 * driver channel to be ENERGISED.  It is NOT the same thing as the MOSFET
 * type: the ULN2003A between the 595 and the MOS gate inverts, so the two
 * must be measured per channel, not derived from "P-MOS vs N-MOS".
 *
 * MEASURED (E01, bit 10 only) -- see board_config.h section 3.5:
 *   bit10 = 1  ->  U9 QC 4.95 V -> U13 OUT4 falls -> Q9 VGS 2.13 V -> 0.64 V
 *   i.e. for this one channel a HIGH bit drives the gate DOWN.
 *
 * That measurement is recorded in BOARD_DRV_MEASURED_ACTIVE_LOW_MASK but is
 * deliberately NOT applied to the configured polarity, because doing so would
 * silently change the pattern produced by the legacy CMD_CELL/CMD_ROWCOL
 * commands and break v1.0.1 compatibility.  Applying it is an explicit,
 * separate decision for the bench-test phase (see BENCH_TEST_PLAN.md).
 */
#ifndef DRIVER_MAP_H
#define DRIVER_MAP_H

#include <stdint.h>
#include "board_config.h"

/* ------------------------------------------------------------------ */
/* Result codes                                                       */
/* ------------------------------------------------------------------ */
#define DRV_OK              0
#define DRV_ERR_UNMAPPED    1   /* this connector line has no 595 bit   */
#define DRV_ERR_BAD_CONN    2
#define DRV_ERR_BAD_BIT     3

/**
 * Translate one cabinet connector line into its 74HC595 bit index.
 *
 * @param conn ADDR_CONN_8PIN / ADDR_CONN_5PIN
 * @param line 0-based line index inside that connector
 * @param bit  receives 0..23
 */
uint8_t drv_line_to_bit(uint8_t conn, uint8_t line, uint8_t *bit);

/**
 * Translate a board-level row/column line of the LEGACY 10x10 model.
 * Kept separate from the cabinet path because the two use different tables.
 *
 * @param is_row 1 = row line, 0 = column line
 * @param idx    0-based line index
 */
uint8_t drv_board_line_to_bit(uint8_t is_row, uint8_t idx, uint8_t *bit);

/** @return the configured active level (0 or 1) of one 595 bit. */
uint8_t drv_active_level(uint8_t bit);

/** Set the configured active level of one 595 bit (runtime, RAM only). */
void drv_set_active_level(uint8_t bit, uint8_t level);

/** @return 1 if this bit's polarity has an actual bench measurement. */
uint8_t drv_polarity_known(uint8_t bit);

/** @return the mask of bits whose polarity has been measured. */
uint32_t drv_polarity_known_mask(void);

/**
 * Build the 24-bit word that leaves EVERY driver channel in its own safe
 * idle state -- not necessarily all zero.
 *
 * This is the only function any caller should use to obtain the idle word.
 * Writing a literal 0x000000 is a bug the moment any channel is configured
 * active-low.
 */
uint32_t drv_idle_pattern(void);

/** @return 1 if the idle pattern equals 0, i.e. the common case today. */
uint8_t drv_idle_is_all_zero(void);

/** Restore the configured polarity table to its compiled-in defaults. */
void drv_polarity_reset(void);

/** @return a 16-bit digest of the (connector line -> bit, level) tables. */
uint16_t drv_checksum(void);

#endif /* DRIVER_MAP_H */
