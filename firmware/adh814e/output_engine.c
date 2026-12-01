/*
 * output_engine.c  --  24-bit output pattern builder
 *
 * TWO PROPERTIES THAT MUST NEVER REGRESS
 * ---------------------------------------------------------------------------
 * 1) SINGLE INTERSECTION.  A plan may energise at most two shift-register
 *    bits (the two axes of one intersection), and it must never energise a
 *    bit that is not one of those two axes.  Everything else is forced to
 *    ITS OWN idle level -- not a blanket zero, because a channel configured
 *    active-low idles HIGH.
 *
 * 2) PER-CHANNEL POLARITY.  Each bit's active level comes from driver_map.c
 *    and is applied bit by bit.  A single global polarity macro (the v1.0.1
 *    approach: ROW_ACTIVE_LEVEL / COL_ACTIVE_LEVEL) cannot express a board
 *    that mixes P-MOS and N-MOS channels, which this one does.
 *
 * MEMORY
 * ---------------------------------------------------------------------------
 * SDCC --model-small places every function local in DSEG, and this part has
 * only ~128 bytes of directly addressable RAM shared with the stack.  All
 * scratch state here therefore lives in xdata.  The output path is only ever
 * entered from the main loop (never from the ISR), so shared scratch is safe:
 * there is no re-entrancy.
 */
#include "output_engine.h"
#include "address_resolver.h"
#include "driver_map.h"
#include "profile.h"
#include "raw24.h"

static __xdata addr_slot_t  s_slot;
static __xdata profile_info_t s_info;
static __xdata uint32_t     s_word;

/* ------------------------------------------------------------------ */
uint8_t out_business_locked(void)
{
    /* RAW24 and the business profiles are mutually exclusive: while the
     * host is holding a diagnostic word on the chain, no business command may
     * rewrite it.  The reverse direction is enforced in raw24_apply(). */
    return raw24_active();
}

/* ------------------------------------------------------------------ */
uint32_t out_idle_pattern(void)
{
    return drv_idle_pattern();
}

/* ------------------------------------------------------------------ */
uint8_t out_pattern_is_multi(uint32_t pattern)
{
    uint8_t bit;
    uint8_t n = 0;

    for (bit = 0; bit < BOARD_595_BIT_COUNT; bit++) {
        uint8_t level;
        uint8_t want;

        level = drv_active_level(bit);
        want  = (uint8_t)((pattern >> bit) & 1UL);

        /* Only count it as energised if it is driven to its ACTIVE level,
         * not merely different from idle. */
        if (want == level) {
            n++;
            if (n > 2)
                return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Force one bit to its active level, and everything else to its idle   */
/* ------------------------------------------------------------------ */
static uint32_t _apply_single(uint8_t bit_a, uint8_t bit_b)
{
    uint8_t bit;

    /* Start from the idle word so an axis that is not named keeps its own
     * safe level, then walk every existing bit explicitly so no channel is
     * ever left at a stale level. */
    s_word = drv_idle_pattern();

    for (bit = 0; bit < BOARD_595_BIT_COUNT; bit++) {
        uint8_t level = drv_active_level(bit);   /* 1 = energise by HIGH */
        uint8_t drive;

        if (bit == bit_a || bit == bit_b)
            drive = level;                       /* energise */
        else
            drive = (uint8_t)(level ? 0 : 1);    /* idle for this channel */

        if (drive)
            s_word |= ((uint32_t)1UL << bit);
        else
            s_word &= ~((uint32_t)1UL << bit);
    }
    return s_word;
}

/* ------------------------------------------------------------------ */
uint8_t out_plan_cell(uint8_t row, uint8_t col, out_plan_t *out)
{
    uint8_t rc;
    uint8_t bit_a = 0xFF;
    uint8_t bit_b = 0xFF;

    if (out == 0)
        return OUT_ERR_RANGE;

    if (out_business_locked())
        return OUT_ERR_BUSY;

    if (!profile_is_valid())
        return OUT_ERR_PROFILE;

    rc = addr_resolve(row, col, &s_slot);
    if (rc == ADDR_ERR_RANGE)
        return OUT_ERR_RANGE;
    if (rc != ADDR_OK)
        return OUT_ERR_MAP;

    /* ---- translate both axes into shift-register bits ---- */
    switch (s_slot.kind) {
    case ADDR_KIND_RAW:
        bit_a = s_slot.line_a;
        bit_b = 0xFF;
        break;

    case ADDR_KIND_BOARD:
        if (drv_board_line_to_bit(1, s_slot.line_a, &bit_a) != DRV_OK)
            return OUT_ERR_MAP;
        if (drv_board_line_to_bit(0, s_slot.line_b, &bit_b) != DRV_OK)
            return OUT_ERR_MAP;
        break;

    case ADDR_KIND_CABINET:
        if (s_slot.conn_a != ADDR_CONN_NONE) {
            if (drv_line_to_bit(s_slot.conn_a, s_slot.line_a, &bit_a) != DRV_OK)
                return OUT_ERR_MAP;
        }
        if (s_slot.conn_b != ADDR_CONN_NONE) {
            if (drv_line_to_bit(s_slot.conn_b, s_slot.line_b, &bit_b) != DRV_OK)
                return OUT_ERR_MAP;
        }
        break;

    default:
        return OUT_ERR_MAP;
    }

    if (bit_a >= BOARD_595_BIT_COUNT)
        return OUT_ERR_MAP;
    if (bit_b != 0xFF && bit_b >= BOARD_595_BIT_COUNT)
        return OUT_ERR_MAP;
    /* An intersection needs two DIFFERENT lines; if the tables collapse both
     * axes onto one bit the mapping is broken, not merely unusual. */
    if (bit_b == bit_a)
        return OUT_ERR_MAP;

    out->pattern = _apply_single(bit_a, bit_b);
    out->bit_a   = bit_a;
    out->bit_b   = bit_b;
    out->level_a = drv_active_level(bit_a);
    out->level_b = (bit_b == 0xFF) ? 0xFF : drv_active_level(bit_b);

    /* "verified" means BOTH channels have a bench-measured polarity.  Today
     * only bit 10 does, so this is normally 0 -- and the host tool reports it
     * as such rather than assuming the polarity is known. */
    if (bit_b == 0xFF)
        out->verified = drv_polarity_known(bit_a);
    else
        out->verified = (uint8_t)(drv_polarity_known(bit_a) &&
                                  drv_polarity_known(bit_b));

    return OUT_OK;
}

/* ------------------------------------------------------------------ */
uint8_t out_plan_raw(uint32_t pattern, out_plan_t *out)
{
    if (out == 0)
        return OUT_ERR_RANGE;

    if (out_business_locked())
        return OUT_ERR_BUSY;

    /* Raw masking is a P00-only debugging facility.  Every other profile
     * must go through the single-intersection resolver. */
    if (profile_selected() != PROFILE_ID_RAW24)
        return OUT_ERR_PROFILE;

    if (!profile_is_valid())
        return OUT_ERR_PROFILE;

    if ((pattern & ~0x00FFFFFFUL) != 0UL)
        return OUT_ERR_MULTI;

    if (out_pattern_is_multi(pattern))
        return OUT_ERR_MULTI;

    out->pattern  = pattern;
    out->bit_a    = 0xFF;
    out->bit_b    = 0xFF;
    out->level_a  = 0xFF;
    out->level_b  = 0xFF;
    out->verified = 0;
    return OUT_OK;
}

/* ------------------------------------------------------------------ */
uint16_t out_mapping_checksum(void)
{
    profile_describe(&s_info);
    return s_info.checksum;
}
