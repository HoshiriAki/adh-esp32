/*
 * output_engine.h  --  24-bit output pattern builder + single-intersection mutex
 *
 * The last pure-logic layer before the shift register.  It owns:
 *   - building the 24-bit word for exactly ONE selected intersection;
 *   - restoring every unselected channel to its own idle level;
 *   - refusing any request that would energise more than one intersection;
 *   - refusing to run while the profile is invalid.
 *
 * It deliberately does NOT own pulse timing: that stays in timer_safety.c,
 * driven by the hardware Timer0, because a pulse must be cut by an interrupt
 * and never by the code path that started it.
 */
#ifndef OUTPUT_ENGINE_H
#define OUTPUT_ENGINE_H

#include <stdint.h>
#include "board_config.h"

/* ------------------------------------------------------------------ */
/* Result codes                                                       */
/* ------------------------------------------------------------------ */
#define OUT_OK              0
#define OUT_ERR_RANGE       1   /* row/col outside the profile          */
#define OUT_ERR_PROFILE     2   /* unknown / invalid profile            */
#define OUT_ERR_MAP         3   /* addressing + driver tables disagree  */
#define OUT_ERR_POLARITY    4   /* would energise an unverified channel */
#define OUT_ERR_MULTI       5   /* more than one intersection requested */
#define OUT_ERR_BUSY        6   /* RAW24 diagnostic hold is active      */

/**
 * @return 1 if a RAW24 hold is keeping the chain away from the business
 *         output path.  Every business drive must refuse while this is set.
 */
uint8_t out_business_locked(void);

/* ------------------------------------------------------------------ */
/* What the engine resolved, for reporting back to the host             */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t pattern;      /* 24-bit word that will be latched          */
    uint8_t  bit_a;        /* 595 bit of axis A (0xFF = not driven)     */
    uint8_t  bit_b;        /* 595 bit of axis B (0xFF = not driven)     */
    uint8_t  level_a;      /* active level of bit A                     */
    uint8_t  level_b;      /* active level of bit B                     */
    uint8_t  verified;     /* 1 = every channel involved has measured
                              polarity; 0 = at least one is inferred     */
} out_plan_t;

/**
 * Build the pattern that energises exactly the requested cell and returns
 * every other channel to its own idle level.
 *
 * Enforces single-intersection exclusivity: the result may never contain an
 * active level on a bit that is not one of the two resolved axes.
 *
 * @return OUT_OK, or OUT_ERR_*
 */
uint8_t out_plan_cell(uint8_t row, uint8_t col, out_plan_t *out);

/**
 * Build a raw 24-bit pattern for controlled engineering debugging (P00).
 *
 * This is the ONLY entry point that accepts an arbitrary mask, and it is
 * accepted only while the RAW24 profile is selected.  It exists so the
 * bench work can drive bits directly; it is NOT a normal unlock interface and
 * must never be reachable from the cabinet profiles.
 *
 * @return OUT_OK, or OUT_ERR_PROFILE / OUT_ERR_MULTI
 */
uint8_t out_plan_raw(uint32_t pattern, out_plan_t *out);

/**
 * @return 1 if `pattern` energises more than one bit relative to the idle
 *         pattern.  Used as a defensive assertion before latching.
 */
uint8_t out_pattern_is_multi(uint32_t pattern);

/** @return the pattern with every channel at its own idle level. */
uint32_t out_idle_pattern(void);

/** @return a digest of the currently selected profile's live mapping. */
uint16_t out_mapping_checksum(void);

#endif /* OUTPUT_ENGINE_H */
