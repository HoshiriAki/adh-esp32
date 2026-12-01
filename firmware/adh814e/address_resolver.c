/*
 * address_resolver.c  --  physical (row, column) -> logical channel pair
 *
 * See address_resolver.h for the layering rules.  Everything here is DATA
 * plus index arithmetic; no shift-register access.
 *
 * EVIDENCE STATUS OF EVERY TABLE IN THIS FILE:  INFERRED / NOT VERIFIED,
 * except where a specific comment cites a measurement.
 */
#include "address_resolver.h"
#include "profile.h"

/* ------------------------------------------------------------------ */
/* P02  CABINET_10X4_8X5_PAIR                                          */
/*                                                                    */
/* Cabinet is 10 rows x 4 columns = 40 locks (E04, USER_CONFIRMED).    */
/* Harness offers 8 + 5 = 13 wires (E04, PHOTO_OBSERVED).              */
/*                                                                    */
/*   group    = (row - 1) / 2                -> 0..4   (5-pin axis)   */
/*   position = ((row - 1) % 2) * 4 + col-1  -> 0..7   (8-pin axis)   */
/*                                                                    */
/* i.e. every TWO physical rows form one 8-slot unit.                  */
/*                                                                    */
/* CORROBORATION (not proof): E04 measured two locks from the SAME     */
/* physical row.  Both reached the 5-pin connector's BLUE wire, and    */
/* they reached DIFFERENT 8-pin wires (orange vs brown).  Under this   */
/* model that is exactly what must happen: same group -> same 5-pin    */
/* line; different column -> different position -> different 8-pin     */
/* line.  The model is therefore CONSISTENT with E04, but 38 of the 40 */
/* cells have never been measured and the wire COLOUR <-> line INDEX   */
/* assignment is entirely unverified.                                  */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* P03  CABINET_10X4_8X5_COLUMN                                        */
/*                                                                    */
/* A deliberately DIFFERENT arrangement, kept as a falsifiable         */
/* alternative rather than as a second guess at the truth:             */
/*                                                                    */
/*   group    = (row - 1) % 5                                          */
/*   position = ((row - 1) / 5) * 4 + col - 1                          */
/*                                                                    */
/* Here two locks in the same physical row land on DIFFERENT 5-pin     */
/* lines, which is the opposite of what E04 observed.  It is retained  */
/* because (a) the E04 sample is only two locks and (b) the wire       */
/* colour order inside each connector has not been measured, so the    */
/* line INDEX assignment could still permute.  Expect P02 to outrank   */
/* P03 until a 40-cell sweep says otherwise.                           */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* CUSTOM table                                                       */
/*                                                                    */
/* All of it lives in xdata: the 8051 has only ~128 bytes of directly  */
/* addressable RAM and the stack needs most of it.                    */
/* ------------------------------------------------------------------ */
static __xdata uint8_t s_cust_defined[ADDR_CUSTOM_CELLS];
static __xdata uint8_t s_cust_a[ADDR_CUSTOM_CELLS];  /* packed conn|line */
static __xdata uint8_t s_cust_b[ADDR_CUSTOM_CELLS];

/* conn in the high nibble, line in the low nibble: 4 bits each is enough
 * for 2 connectors x 8 lines. */
#define PACK(conn, line)  (uint8_t)((((conn) & 0x0F) << 4) | ((line) & 0x0F))
#define UNPACK_CONN(v)    (uint8_t)(((v) >> 4) & 0x0F)
#define UNPACK_LINE(v)    (uint8_t)((v) & 0x0F)

uint8_t addr_conn_lines(uint8_t conn)
{
    if (conn == ADDR_CONN_8PIN)
        return (uint8_t)BOARD_HARNESS_8PIN_LINES;
    if (conn == ADDR_CONN_5PIN)
        return (uint8_t)BOARD_HARNESS_5PIN_LINES;
    return 0;
}

/* ------------------------------------------------------------------ */
uint8_t addr_rows(void)
{
    switch (profile_selected()) {
    case PROFILE_ID_RAW24:  return 1;
    case PROFILE_ID_LEGACY: return (uint8_t)BOARD_ROWS;
    default:                return (uint8_t)BOARD_CABINET_ROWS;
    }
}

uint8_t addr_cols(void)
{
    switch (profile_selected()) {
    case PROFILE_ID_RAW24:  return (uint8_t)BOARD_595_BIT_COUNT;
    case PROFILE_ID_LEGACY: return (uint8_t)BOARD_COLS;
    default:                return (uint8_t)BOARD_CABINET_COLS;
    }
}

uint8_t addr_is_cabinet(void)
{
    uint8_t id = profile_selected();
    return (uint8_t)(id == PROFILE_ID_PAIR ||
                     id == PROFILE_ID_COLUMN ||
                     id == PROFILE_ID_CUSTOM);
}

uint8_t addr_slot_equal(const addr_slot_t *a, const addr_slot_t *b)
{
    if (a == 0 || b == 0)
        return 0;
    return (uint8_t)(a->kind == b->kind &&
                     a->conn_a == b->conn_a && a->line_a == b->line_a &&
                     a->conn_b == b->conn_b && a->line_b == b->line_b);
}

/* ------------------------------------------------------------------ */
uint8_t addr_resolve(uint8_t row, uint8_t col, addr_slot_t *out)
{
    uint8_t id;

    if (out == 0)
        return ADDR_ERR_RANGE;

    id = profile_selected();

    switch (id) {
    case PROFILE_ID_RAW24:
        /* One "row" of 24 raw shift-register bits; no cabinet meaning. */
        if (row != 1 || col < 1 || col > BOARD_595_BIT_COUNT)
            return ADDR_ERR_RANGE;
        out->kind   = ADDR_KIND_RAW;
        out->conn_a = ADDR_CONN_NONE;
        out->line_a = (uint8_t)(col - 1);   /* raw bit index */
        out->conn_b = ADDR_CONN_NONE;
        out->line_b = ADDR_LINE_NONE;
        return ADDR_OK;

    case PROFILE_ID_LEGACY:
        /* The shipped 10x10 model: row N = bit N-1, column N = bit 9+N. */
        if (row < 1 || row > BOARD_ROWS || col < 1 || col > BOARD_COLS)
            return ADDR_ERR_RANGE;
        out->kind   = ADDR_KIND_BOARD;
        out->conn_a = ADDR_CONN_NONE;
        out->line_a = (uint8_t)(row - 1);   /* board row index */
        out->conn_b = ADDR_CONN_NONE;
        out->line_b = (uint8_t)(col - 1);   /* board column index */
        return ADDR_OK;

    case PROFILE_ID_PAIR: {
        uint8_t group, position;

        if (row < 1 || row > BOARD_CABINET_ROWS)
            return ADDR_ERR_RANGE;
        if (col < 1 || col > BOARD_CABINET_COLS)
            return ADDR_ERR_RANGE;

        group    = (uint8_t)((row - 1) / 2);
        position = (uint8_t)((((row - 1) % 2) * BOARD_CABINET_COLS)
                             + (col - 1));

        out->kind   = ADDR_KIND_CABINET;
        out->conn_a = ADDR_CONN_5PIN;
        out->line_a = group;      /* 5-pin axis */
        out->conn_b = ADDR_CONN_8PIN;
        out->line_b = position;   /* 8-pin axis */
        return ADDR_OK;
    }

    case PROFILE_ID_COLUMN: {
        uint8_t group, position;

        if (row < 1 || row > BOARD_CABINET_ROWS)
            return ADDR_ERR_RANGE;
        if (col < 1 || col > BOARD_CABINET_COLS)
            return ADDR_ERR_RANGE;

        group    = (uint8_t)((row - 1) % 5);
        position = (uint8_t)((((row - 1) / 5) * BOARD_CABINET_COLS)
                             + (col - 1));

        out->kind   = ADDR_KIND_CABINET;
        out->conn_a = ADDR_CONN_5PIN;
        out->line_a = group;      /* 5-pin axis */
        out->conn_b = ADDR_CONN_8PIN;
        out->line_b = position;   /* 8-pin axis */
        return ADDR_OK;
    }

    case PROFILE_ID_CUSTOM: {
        uint8_t cell, packed_a, packed_b;

        if (row < 1 || row > BOARD_CABINET_ROWS)
            return ADDR_ERR_RANGE;
        if (col < 1 || col > BOARD_CABINET_COLS)
            return ADDR_ERR_RANGE;

        cell = (uint8_t)((row - 1) * BOARD_CABINET_COLS + (col - 1));
        if (!s_cust_defined[cell])
            return ADDR_ERR_UNDEFINED;

        packed_a = s_cust_a[cell];
        packed_b = s_cust_b[cell];
        out->kind   = ADDR_KIND_CABINET;
        out->conn_a = UNPACK_CONN(packed_a);
        out->line_a = UNPACK_LINE(packed_a);
        out->conn_b = UNPACK_CONN(packed_b);
        out->line_b = UNPACK_LINE(packed_b);
        return ADDR_OK;
    }

    default:
        return ADDR_ERR_UNSUPPORTED;
    }
}

/* ------------------------------------------------------------------ */
/* CUSTOM table management                                            */
/* ------------------------------------------------------------------ */
void addr_custom_reset(void)
{
    uint8_t i;
    for (i = 0; i < ADDR_CUSTOM_CELLS; i++) {
        s_cust_defined[i] = 0;
        s_cust_a[i] = 0;
        s_cust_b[i] = 0;
    }
}

uint8_t addr_custom_set(uint8_t cell, uint8_t conn_a, uint8_t line_a,
                        uint8_t conn_b, uint8_t line_b)
{
    uint8_t i;

    if (cell >= ADDR_CUSTOM_CELLS)
        return ADDR_ERR_RANGE;

    /* Both axes must exist and must fit their connector. */
    if (addr_conn_lines(conn_a) == 0 || addr_conn_lines(conn_b) == 0)
        return ADDR_ERR_UNSUPPORTED;
    if (line_a >= addr_conn_lines(conn_a) || line_b >= addr_conn_lines(conn_b))
        return ADDR_ERR_RANGE;

    /* The two axes must not be the same wire: that would short one
     * connector line onto itself instead of selecting an intersection. */
    if (conn_a == conn_b && line_a == line_b)
        return ADDR_ERR_CONFLICT;

    /* A duplicated pair means two physical locks resolve to the same
     * electrical intersection -- exactly the wiring conflict this table
     * exists to detect. */
    for (i = 0; i < ADDR_CUSTOM_CELLS; i++) {
        uint8_t pa, pb;
        if (!s_cust_defined[i] || i == cell)
            continue;
        pa = s_cust_a[i];
        pb = s_cust_b[i];
        if (UNPACK_CONN(pa) == conn_a && UNPACK_LINE(pa) == line_a &&
            UNPACK_CONN(pb) == conn_b && UNPACK_LINE(pb) == line_b)
            return ADDR_ERR_CONFLICT;
        if (UNPACK_CONN(pa) == conn_b && UNPACK_LINE(pa) == line_b &&
            UNPACK_CONN(pb) == conn_a && UNPACK_LINE(pb) == line_a)
            return ADDR_ERR_CONFLICT;
    }

    s_cust_a[cell] = PACK(conn_a, line_a);
    s_cust_b[cell] = PACK(conn_b, line_b);
    s_cust_defined[cell] = 1;
    return ADDR_OK;
}

uint8_t addr_custom_defined(void)
{
    uint8_t i, n = 0;
    for (i = 0; i < ADDR_CUSTOM_CELLS; i++) {
        if (s_cust_defined[i])
            n++;
    }
    return n;
}

uint8_t addr_custom_complete(void)
{
    return (uint8_t)(addr_custom_defined() == ADDR_CUSTOM_CELLS);
}
