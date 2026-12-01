/*
 * matrix_map.h  --  pure (hardware-free) 24-bit <-> matrix mapping logic
 *
 * Kept free of SFR access so it can be unit-tested on a host compiler.
 */
#ifndef MATRIX_MAP_H
#define MATRIX_MAP_H

#include <stdint.h>
#include "board_config.h"

/* Offset of the first shift-register bit of each group.  Used by the jog
 * command to report what it actually drove. */
#define MATRIX_ROW_BIT_FIRST   0
#define MATRIX_COL_BIT_FIRST   0

/** Build the "everything off" 24-bit pattern. */
uint32_t matrix_off_pattern(void);

/**
 * Build the pattern that energises exactly one cell.
 * @return 1 on success, 0 if row/col are out of range or the mapping table
 *         is inconsistent (duplicate bit assigned to two lines).
 */
uint8_t matrix_build_cell(uint8_t row, uint8_t col, uint32_t *out);

/**
 * Build a raw jog pattern from one or two shift-register bit indices.
 * @param bit_a 0..23 required
 * @param bit_b 0..23, or 0xFF for "no second bit"
 * @return 1 on success, 0 on invalid input
 */
uint8_t matrix_build_bits(uint8_t bit_a, uint8_t bit_b, uint32_t *out);

/** Convert a 1..100 cell number into row/col (both 1-based). */
uint8_t matrix_cell_to_rowcol(uint16_t cell, uint8_t *row, uint8_t *col);

/** @return 1 if the mapping table has no duplicates and stays in range. */
uint8_t matrix_map_is_valid(void);

#endif /* MATRIX_MAP_H */
