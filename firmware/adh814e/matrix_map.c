/*
 * matrix_map.c  --  pure 24-bit <-> (row, column) mapping
 */
#include "matrix_map.h"

/* 0-based shift-register bit driven by row n / column n. */
static const __code uint8_t s_row_bit[BOARD_ROWS] = BOARD_ROW_BIT_LIST;
static const __code uint8_t s_col_bit[BOARD_COLS] = BOARD_COL_BIT_LIST;

uint32_t matrix_off_pattern(void)
{
    return (uint32_t)BOARD_595_OFF_PATTERN;
}

/* Force bit `idx` to the "line energised" level of the given role. */
static uint32_t _set_active(uint32_t pattern, uint8_t idx, uint8_t level)
{
    if (idx >= BOARD_595_BIT_COUNT)
        return pattern;
    if (level) {
        pattern |= (uint32_t)1UL << idx;
    } else {
        pattern &= ~((uint32_t)1UL << idx);
    }
    return pattern;
}

uint8_t matrix_build_cell(uint8_t row, uint8_t col, uint32_t *out)
{
    uint32_t pattern;

    if (row < 1 || row > BOARD_ROWS)
        return 0;
    if (col < 1 || col > BOARD_COLS)
        return 0;
    if (out == 0)
        return 0;

    pattern = matrix_off_pattern();
    pattern = _set_active(pattern, s_row_bit[row - 1], ROW_ACTIVE_LEVEL);
    pattern = _set_active(pattern, s_col_bit[col - 1], COL_ACTIVE_LEVEL);

    *out = pattern;
    return 1;
}

uint8_t matrix_build_bits(uint8_t bit_a, uint8_t bit_b, uint32_t *out)
{
    uint32_t pattern;

    if (out == 0)
        return 0;
    if (bit_a >= BOARD_595_BIT_COUNT)
        return 0;
    if (bit_b != 0xFF && bit_b >= BOARD_595_BIT_COUNT)
        return 0;
    if (bit_b == bit_a)
        bit_b = 0xFF;          /* same bit twice == single-bit jog */

    pattern = matrix_off_pattern();
    /* Jog drives raw bits, independent of the row/column polarity macros:
     * "1" always means "this output energised". */
    pattern = _set_active(pattern, bit_a, 1);
    if (bit_b != 0xFF)
        pattern = _set_active(pattern, bit_b, 1);

    *out = pattern;
    return 1;
}

uint8_t matrix_cell_to_rowcol(uint16_t cell, uint8_t *row, uint8_t *col)
{
    if (row == 0 || col == 0)
        return 0;
    if (cell < 1 || cell > BOARD_CELL_COUNT)
        return 0;
    *row = (uint8_t)(((cell - 1) / BOARD_COLS) + 1);
    *col = (uint8_t)(((cell - 1) % BOARD_COLS) + 1);
    return 1;
}

static uint8_t _bit_in_list(uint8_t idx, const __code uint8_t *list, uint8_t n)
{
    uint8_t i;
    for (i = 0; i < n; i++) {
        if (list[i] == idx)
            return 1;
    }
    return 0;
}

uint8_t matrix_map_is_valid(void)
{
    uint8_t i, j;

    for (i = 0; i < BOARD_ROWS; i++) {
        if (s_row_bit[i] >= BOARD_595_BIT_COUNT)
            return 0;
        for (j = 0; j < i; j++) {
            if (s_row_bit[j] == s_row_bit[i])
                return 0;
        }
        if (_bit_in_list(s_row_bit[i], s_col_bit, BOARD_COLS))
            return 0; /* a bit used by both a row and a column */
    }
    for (i = 0; i < BOARD_COLS; i++) {
        if (s_col_bit[i] >= BOARD_595_BIT_COUNT)
            return 0;
        for (j = 0; j < i; j++) {
            if (s_col_bit[j] == s_col_bit[i])
                return 0;
        }
    }
    return 1;
}
