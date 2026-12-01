/*
 * address_resolver.h  --  physical (row, column) -> logical channel pair
 *
 * This is the "algorithm" layer: it decides WHICH two lines make up a given
 * physical lock position.  It knows nothing about shift registers, MOSFET
 * polarity or pulse timing.
 *
 * Three independent mapping steps are kept apart on purpose, so that a new
 * bench measurement only edits data:
 *
 *   1. physical (row,col) -> (connector, line)        -- THIS module
 *   2. (connector, line)  -> 74HC595 bit              -- driver_map.c
 *   3. 595 bit            -> active electrical level  -- driver_map.c
 *
 * NONE of the cabinet tables below is a verified mapping.  The only measured
 * anchors that exist today are:
 *   - 74HC595 bit order (bit 0..7 U8, 8..15 U9, 16..23 U10), CONFIRMED both
 *     by E01 (bit10 -> U9 pin 2 / QC) and by the shift direction in source;
 *   - two lock harness continuity readings (E04) that are COMPATIBLE with an
 *     8 x 5 matrix but do not identify any particular cell.
 */
#ifndef ADDRESS_RESOLVER_H
#define ADDRESS_RESOLVER_H

#include <stdint.h>
#include "board_config.h"

/* ------------------------------------------------------------------ */
/* What kind of lines a resolved slot refers to                       */
/* ------------------------------------------------------------------ */
#define ADDR_KIND_CABINET   0   /* the real 8-pin / 5-pin harness       */
#define ADDR_KIND_BOARD     1   /* the board-level 10x10 row/col model  */
#define ADDR_KIND_RAW       2   /* raw shift-register bit index         */

/* Connector identifiers (the two white harness connectors, E04). */
#define ADDR_CONN_8PIN   0     /* 8 wires: red, black, grey, yellow, green,
                                  orange, brown, purple (photo order)      */
#define ADDR_CONN_5PIN   1     /* 5 wires: pale blue-grey, green, pink,
                                  brown, blue (photo order)                */
#define ADDR_CONN_NONE   0xFF  /* axis not driven by a connector          */

#define ADDR_LINE_NONE   0xFF  /* axis not driven                         */

/* ------------------------------------------------------------------ */
/* Result codes                                                       */
/* ------------------------------------------------------------------ */
#define ADDR_OK                0
#define ADDR_ERR_RANGE         1   /* row/col outside the profile       */
#define ADDR_ERR_UNSUPPORTED   2   /* profile has no addressable cell   */
#define ADDR_ERR_UNDEFINED     3   /* custom cell not programmed        */
#define ADDR_ERR_CONFLICT      4   /* cell resolves to a duplicate pair */

/* ------------------------------------------------------------------ */
/* One resolved intersection, in wiring terms                          */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t kind;     /* ADDR_KIND_*                                    */
    uint8_t conn_a;   /* ADDR_CONN_* (cabinet) or ADDR_CONN_NONE        */
    uint8_t line_a;   /* cabinet line / board row index / raw bit index */
    uint8_t conn_b;   /* ADDR_CONN_* (cabinet) or ADDR_CONN_NONE        */
    uint8_t line_b;   /* cabinet line / board col index                 */
} addr_slot_t;

/**
 * Resolve one physical position to the two lines that select it.
 *
 * @param row  1..profile rows
 * @param col  1..profile columns
 * @return ADDR_OK or one of the ADDR_ERR_* codes
 */
uint8_t addr_resolve(uint8_t row, uint8_t col, addr_slot_t *out);

/** Dimensions of the selected profile. */
uint8_t addr_rows(void);
uint8_t addr_cols(void);

/** @return 1 if the selected profile addresses the real cabinet layout. */
uint8_t addr_is_cabinet(void);

/** @return 1 if the two slots select the same electrical intersection. */
uint8_t addr_slot_equal(const addr_slot_t *a, const addr_slot_t *b);

/* ------------------------------------------------------------------ */
/* CUSTOM profile table (RAM only, lost at power-down)                 */
/* ------------------------------------------------------------------ */
#define ADDR_CUSTOM_CELLS  (BOARD_CABINET_ROWS * BOARD_CABINET_COLS)  /* 40 */

/** Reset the CUSTOM table to "every cell undefined". */
void addr_custom_reset(void);

/**
 * Program one CUSTOM cell.  Both lines must exist, be distinct, fit their
 * connector, and must not duplicate an existing cell.
 *
 * @param cell 0..ADDR_CUSTOM_CELLS-1, in row-major 10x4 order
 */
uint8_t addr_custom_set(uint8_t cell, uint8_t conn_a, uint8_t line_a,
                        uint8_t conn_b, uint8_t line_b);

/** @return 1 if every CUSTOM cell is programmed and conflict-free. */
uint8_t addr_custom_complete(void);

/** @return the number of programmed CUSTOM cells. */
uint8_t addr_custom_defined(void);

/** @return number of lines the given connector can carry (0 if unknown). */
uint8_t addr_conn_lines(uint8_t conn);

#endif /* ADDRESS_RESOLVER_H */
