/*
 * driver_map.c  --  (cabinet line) -> (74HC595 bit, active level)
 *
 * ---------------------------------------------------------------------------
 * EVIDENCE STATUS:  the two connector->bit tables below are CANDIDATE
 * arrangements with NO measurement behind them.  They exist so that the
 * software stack, the protocol and the host calibration tool can be built and
 * unit-tested now, while the cabinet is still only partly traced.  Every
 * cell they produce must be re-measured at the bench before anyone treats a
 * "door opened" result as a confirmed mapping.
 *
 * What IS measured today (E01 + source cross-check):
 *   bit 0..7   -> U8  QA..QH        (shift order, confirmed by E01 bit10
 *   bit 8..15  -> U9  QA..QH         landing on U9 pin 2 / QC, and by the
 *   bit 16..23 -> U10 QA..QH         MSB-first shift loop in hc595_matrix.c)
 *
 * What is NOT measured:
 *   which ULN2003A channel serves which cabinet connector wire;
 *   which white-connector wire is which line index;
 *   the drive polarity of any channel except bit 10.
 * ---------------------------------------------------------------------------
 */
#include "driver_map.h"
#include "address_resolver.h"

/* ------------------------------------------------------------------ */
/* Cabinet connector -> 595 bit                                       */
/*                                                                    */
/* CANDIDATE ONLY.  0xFF = this connector line drives nothing.        */
/*                                                                    */
/* 5-pin connector (E04 photo order: pale blue-grey, green, pink,     */
/* brown, blue).  Candidate: the five ULN2003A channels U13 IN1..IN5  */
/* fed from the low half of U8, bits 0..4.                            */
/*                                                                    */
/* 8-pin connector (E04 photo order: red, black, grey, yellow, green, */
/* orange, brown, purple).  Candidate: the eight outputs of U9,       */
/* bits 8..15, because E01 proved bit 10 lands on U9 and is already   */
/* known to drive a real MOS gate through U13 IN4.                    */
/* ------------------------------------------------------------------ */
static const uint8_t __code s_conn5_bit[BOARD_HARNESS_5PIN_LINES] = {
    0, 1, 2, 3, 4
};

static const uint8_t __code s_conn8_bit[BOARD_HARNESS_8PIN_LINES] = {
    8, 9, 10, 11, 12, 13, 14, 15
};

/* Board-level LEGACY 10x10 tables.  These reproduce BOARD_ROW_BIT_LIST and
 * BOARD_COL_BIT_LIST exactly; they are a separate copy so that the cabinet
 * tables can never accidentally change the shipped 10x10 behaviour. */
static const uint8_t __code s_board_row_bit[BOARD_ROWS] = BOARD_ROW_BIT_LIST;
static const uint8_t __code s_board_col_bit[BOARD_COLS] = BOARD_COL_BIT_LIST;

/* ------------------------------------------------------------------ */
/* Per-bit drive polarity (RAM, runtime configurable)                  */
/*                                                                    */
/* s_active_low is a MASK: bit N set means "channel N is energised when   */
/* its 74HC595 output is LOW".  Clearing all bits therefore means the    */
/* compiled-in default: every channel is energised by a HIGH level,      */
/* which is exactly what v1.0.1 assumed (ROW_ACTIVE_LEVEL = 1,           */
/* COL_ACTIVE_LEVEL = 1, BOARD_595_OFF_PATTERN = 0).                     */
/*                                                                    */
/* In xdata: the 8051 has ~128 bytes of directly addressable RAM and    */
/* the stack shares it.  Everything mutable in this firmware lives in   */
/* the 2 KB xdata for that reason (see timer_safety.c).                 */
/* ------------------------------------------------------------------ */
static __xdata uint32_t s_active_low;

void drv_polarity_reset(void)
{
    /* Compiled-in default: every channel energised by a HIGH bit.  This
     * reproduces the v1.0.1 release behaviour exactly. */
    s_active_low = 0x000000UL;
}

/* ------------------------------------------------------------------ */
uint8_t drv_line_to_bit(uint8_t conn, uint8_t line, uint8_t *bit)
{
    if (bit == 0)
        return DRV_ERR_BAD_BIT;

    if (conn == ADDR_CONN_5PIN) {
        if (line >= BOARD_HARNESS_5PIN_LINES)
            return DRV_ERR_UNMAPPED;
        *bit = s_conn5_bit[line];
        return (*bit < BOARD_595_BIT_COUNT) ? DRV_OK : DRV_ERR_UNMAPPED;
    }
    if (conn == ADDR_CONN_8PIN) {
        if (line >= BOARD_HARNESS_8PIN_LINES)
            return DRV_ERR_UNMAPPED;
        *bit = s_conn8_bit[line];
        return (*bit < BOARD_595_BIT_COUNT) ? DRV_OK : DRV_ERR_UNMAPPED;
    }
    return DRV_ERR_BAD_CONN;
}

uint8_t drv_board_line_to_bit(uint8_t is_row, uint8_t idx, uint8_t *bit)
{
    if (bit == 0)
        return DRV_ERR_BAD_BIT;

    if (is_row) {
        if (idx >= BOARD_ROWS)
            return DRV_ERR_UNMAPPED;
        *bit = s_board_row_bit[idx];
    } else {
        if (idx >= BOARD_COLS)
            return DRV_ERR_UNMAPPED;
        *bit = s_board_col_bit[idx];
    }
    return (*bit < BOARD_595_BIT_COUNT) ? DRV_OK : DRV_ERR_UNMAPPED;
}

/* ------------------------------------------------------------------ */
uint8_t drv_active_level(uint8_t bit)
{
    if (bit >= BOARD_595_BIT_COUNT)
        return 1;

    /* Energised-by-HIGH is the default; only a bit flagged in the mask is
     * energised by LOW. */
    if (s_active_low & ((uint32_t)1UL << bit))
        return 0;
    return 1;
}

void drv_set_active_level(uint8_t bit, uint8_t level)
{
    if (bit >= BOARD_595_BIT_COUNT)
        return;
    if (level == 0)
        s_active_low |= ((uint32_t)1UL << bit);    /* energise by LOW  */
    else
        s_active_low &= ~((uint32_t)1UL << bit);   /* energise by HIGH */
}

uint8_t drv_polarity_known(uint8_t bit)
{
    if (bit >= BOARD_595_BIT_COUNT)
        return 0;
    return (uint8_t)((BOARD_DRV_POLARITY_KNOWN_MASK >> bit) & 1UL);
}

uint32_t drv_polarity_known_mask(void)
{
    return (uint32_t)BOARD_DRV_POLARITY_KNOWN_MASK;
}

/* ------------------------------------------------------------------ */
uint32_t drv_idle_pattern(void)
{
    /* Every channel that is energised by a LOW level must sit HIGH when
     * idle, and vice versa.  With the default (no active-low channels) this
     * is 0x000000, identical to the v1.0.1 idle word. */
    return s_active_low & 0x00FFFFFFUL;
}

uint8_t drv_idle_is_all_zero(void)
{
    return (uint8_t)(drv_idle_pattern() == 0UL);
}

/* ------------------------------------------------------------------ */
uint16_t drv_checksum(void)
{
    uint16_t sum = 0x0000;
    uint8_t  i;

    for (i = 0; i < BOARD_HARNESS_5PIN_LINES; i++)
        sum = (uint16_t)(sum + (uint16_t)(i + 1) * (uint16_t)s_conn5_bit[i]);
    for (i = 0; i < BOARD_HARNESS_8PIN_LINES; i++)
        sum = (uint16_t)(sum + (uint16_t)(i + 9) * (uint16_t)s_conn8_bit[i]);
    for (i = 0; i < BOARD_ROWS; i++)
        sum = (uint16_t)(sum + (uint16_t)(i + 21) * (uint16_t)s_board_row_bit[i]);
    for (i = 0; i < BOARD_COLS; i++)
        sum = (uint16_t)(sum + (uint16_t)(i + 33) * (uint16_t)s_board_col_bit[i]);

    /* Fold the polarity table in too: a changed polarity is a changed
     * electrical mapping and must change the digest. */
    sum = (uint16_t)(sum ^ (uint16_t)(s_active_low & 0xFFFFUL));
    sum = (uint16_t)(sum ^ (uint16_t)((s_active_low >> 16) & 0xFFUL));
    return sum;
}
