/*
 * profile.c  --  profile manager: WHICH addressing strategy is active
 *
 * The profile manager owns no hardware.  It answers three questions:
 *   - which profile id is selected right now;
 *   - is that profile's mapping self-consistent;
 *   - what does the host need to know to interpret the answer (version,
 *     dimensions, checksum, evidence level, capabilities).
 *
 * SAFETY:
 *   - one profile at a time, always;
 *   - the selection may only change while the output machine is IDLE;
 *   - RAM only, no EEPROM: a reboot returns to PROFILE_DEFAULT_ID.
 *
 * MEMORY NOTE: the 8051 has ~128 bytes of directly addressable RAM and the
 * stack lives there too.  All state in this module therefore lives in the
 * 2 KB xdata, exactly like timer_safety.c does.  `static const` tables that
 * never change are placed in __code.
 */
#include "profile.h"
#include "address_resolver.h"
#include "driver_map.h"
#include "timer_safety.h"

static __xdata uint8_t s_selected;
static __xdata profile_info_t s_info;

/* A 256-bit occupancy map used by the duplicate-intersection check.  One bit
 * per possible (axis-A wire, axis-B wire) combination; see _slot_key(). */
#define OCC_BYTES 32
static __xdata uint8_t s_occ[OCC_BYTES];

/*
 * MEMORY: SDCC --model-small puts function locals in DSEG, and this part has
 * only ~128 bytes of directly addressable RAM shared with the stack.  The
 * scratch slot below therefore lives in xdata.  Safe as shared scratch
 * because the profile layer is only ever entered from the main loop.
 */
static __xdata addr_slot_t s_scan_slot;

/* ------------------------------------------------------------------ */
/* Static profile table (code space)                                  */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t rows;
    uint8_t cols;
    uint8_t flags;
    uint8_t evidence;
} profile_def_t;

static const profile_def_t __code s_defs[PROFILE_COUNT] = {
    /* P00 RAW24 : one pseudo-row of 24 raw shift-register bits.  The BIT
     * ORDER is measured (E01); what each bit physically drives is not. */
    { 1, BOARD_595_BIT_COUNT,
      PROFILE_FLAG_RAW_BITS,
      PROFILE_EV_PARTIAL },

    /* P01 LEGACY_10X10 : the shipped v1.0.1 board assumption.  Preserved
     * bit-for-bit so the existing CMD_CELL / CMD_ROWCOL behaviour is
     * unchanged for a freshly flashed board. */
    { BOARD_ROWS, BOARD_COLS,
      0,
      PROFILE_EV_INFERRED },

    /* P02 / P03 : the two cabinet 8x5 candidate models. */
    { BOARD_CABINET_ROWS, BOARD_CABINET_COLS,
      PROFILE_FLAG_CABINET | PROFILE_FLAG_RUNTIME_MAP,
      PROFILE_EV_INFERRED },
    { BOARD_CABINET_ROWS, BOARD_CABINET_COLS,
      PROFILE_FLAG_CABINET | PROFILE_FLAG_RUNTIME_MAP,
      PROFILE_EV_INFERRED },

    /* P04 CUSTOM : operator-programmed at run time, RAM only. */
    { BOARD_CABINET_ROWS, BOARD_CABINET_COLS,
      PROFILE_FLAG_CABINET | PROFILE_FLAG_RUNTIME_MAP,
      PROFILE_EV_NONE }
};

/* ------------------------------------------------------------------ */
/* Helpers                                                            */
/* ------------------------------------------------------------------ */

/* Canonical key for one intersection, folded into 0..255.
 *
 * A single profile always resolves to ONE kind, so the three key spaces below
 * never mix inside one validity run and they are allowed to overlap.
 *
 *   CABINET : unordered wire pair.  wire id = conn*8 + line (0..15), so the
 *             key = low*16 + high covers all 120 distinct pairs in 0..255.
 *   BOARD   : the legacy 10x10 model.  key = row*10 + col  (0..99).
 *   RAW     : a single shift-register bit.  key = bit index (0..23).
 */
static uint8_t _slot_key(const addr_slot_t *s)
{
    if (s->kind == ADDR_KIND_BOARD)
        return (uint8_t)(s->line_a * BOARD_COLS + s->line_b);

    if (s->kind == ADDR_KIND_RAW)
        return s->line_a;

    {
        uint8_t w1 = (uint8_t)(s->conn_a * 8 + s->line_a);
        uint8_t w2 = (uint8_t)(s->conn_b * 8 + s->line_b);

        if (w1 > w2) {
            uint8_t t = w1;
            w1 = w2;
            w2 = t;
        }
        return (uint8_t)(w1 * 16 + w2);
    }
}

static void _occ_clear(void)
{
    uint8_t i;
    for (i = 0; i < OCC_BYTES; i++)
        s_occ[i] = 0;
}

/* @return 1 if `key` was already set (i.e. a duplicate). */
static uint8_t _occ_test_and_set(uint8_t key)
{
    uint8_t  idx = (uint8_t)(key >> 3);
    uint8_t  msk = (uint8_t)(1u << (key & 0x07));

    if (s_occ[idx] & msk)
        return 1;
    s_occ[idx] |= msk;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Validity                                                           */
/* ------------------------------------------------------------------ */

/*
 * Walk every cell of the selected profile and decide whether the whole
 * mapping holds together:
 *   - every cell must resolve;
 *   - every referenced connector line must have a 595 bit behind it;
 *   - no two cells may select the same intersection.
 *
 * CUSTOM may be filled in one cell at a time, but it is not VALID until all
 * 40 cells are present -- a half-programmed profile must never be offered as
 * a usable addressing scheme.
 *
 * Linear in the number of cells: the occupancy map is a bit per possible
 * wire pair, so there is no nested scan.
 */
static uint8_t _compute_valid(void)
{
    uint8_t    id = s_selected;
    uint8_t    rows = s_defs[id].rows;
    uint8_t    cols = s_defs[id].cols;
    uint8_t    r, c;

    if (id == PROFILE_ID_CUSTOM && !addr_custom_complete())
        return 0;

    _occ_clear();

    for (r = 1; r <= rows; r++) {
        for (c = 1; c <= cols; c++) {
            if (addr_resolve(r, c, &s_scan_slot) != ADDR_OK)
                return 0;

            if (s_scan_slot.conn_a != ADDR_CONN_NONE) {
                uint8_t bit;
                if (drv_line_to_bit(s_scan_slot.conn_a, s_scan_slot.line_a,
                                    &bit) != DRV_OK)
                    return 0;
            }
            if (s_scan_slot.conn_b != ADDR_CONN_NONE) {
                uint8_t bit;
                if (drv_line_to_bit(s_scan_slot.conn_b, s_scan_slot.line_b,
                                    &bit) != DRV_OK)
                    return 0;
            }
            if (_occ_test_and_set(_slot_key(&s_scan_slot)))
                return 0;          /* two locks on one intersection */
        }
    }
    return 1;
}

static uint16_t _compute_checksum(void)
{
    uint16_t sum = (uint16_t)(0x1500u ^ (uint16_t)s_selected);
    uint8_t  r, c;
    uint8_t  rows = s_defs[s_selected].rows;
    uint8_t  cols = s_defs[s_selected].cols;

    for (r = 1; r <= rows; r++) {
        for (c = 1; c <= cols; c++) {
            if (addr_resolve(r, c, &s_scan_slot) != ADDR_OK)
                continue;
            sum = (uint16_t)(sum + (uint16_t)(r * 31 + c * 7));
            if (s_scan_slot.conn_a != ADDR_CONN_NONE)
                sum = (uint16_t)(sum + (uint16_t)((s_scan_slot.conn_a + 1) * 13
                                                  + s_scan_slot.line_a * 3 + 1));
            if (s_scan_slot.conn_b != ADDR_CONN_NONE)
                sum = (uint16_t)(sum + (uint16_t)((s_scan_slot.conn_b + 1) * 17
                                                  + s_scan_slot.line_b * 5 + 2));
        }
    }
    sum = (uint16_t)(sum ^ drv_checksum());
    return sum;
}

/* ------------------------------------------------------------------ */
void profile_refresh(void)
{
    s_info.id       = s_selected;
    s_info.version  = PROFILE_TABLE_VERSION;
    s_info.rows     = s_defs[s_selected].rows;
    s_info.cols     = s_defs[s_selected].cols;
    s_info.flags    = s_defs[s_selected].flags;
    s_info.evidence = s_defs[s_selected].evidence;
    s_info.valid    = _compute_valid();
    s_info.checksum = _compute_checksum();
}

void profile_init(void)
{
    drv_polarity_reset();
    addr_custom_reset();
    s_selected = PROFILE_DEFAULT_ID;
    profile_refresh();
}

uint8_t profile_exists(uint8_t id)
{
    return (uint8_t)(id < PROFILE_COUNT);
}

uint8_t profile_select(uint8_t id)
{
    uint8_t prev;

    if (!profile_exists(id))
        return PROFILE_RES_BAD_ID;

    /* Refuse to swap the addressing strategy while anything is live.
     * safety_state() is IDLE only when no pulse runs and the post-pulse
     * cooldown has expired. */
    if (safety_state() != LOCK_STATE_IDLE)
        return PROFILE_RES_BUSY;

    prev = s_selected;
    s_selected = id;
    profile_refresh();

    if (!s_info.valid) {
        /* Reject a profile whose mapping does not hold together, and stay on
         * the previous one rather than leaving the board with no strategy. */
        s_selected = prev;
        profile_refresh();
        return PROFILE_RES_INVALID;
    }

    return PROFILE_RES_OK;
}

uint8_t profile_selected(void)
{
    return s_selected;
}

uint8_t profile_is_valid(void)
{
    return s_info.valid;
}

void profile_describe(profile_info_t *out)
{
    if (out == 0)
        return;
    *out = s_info;
}

const char *profile_name(uint8_t id)
{
    switch (id) {
    case PROFILE_ID_RAW24:  return "RAW24";
    case PROFILE_ID_LEGACY: return "LEGACY_10X10";
    case PROFILE_ID_PAIR:   return "CABINET_10X4_8X5_PAIR";
    case PROFILE_ID_COLUMN: return "CABINET_10X4_8X5_COLUMN";
    case PROFILE_ID_CUSTOM: return "CUSTOM";
    default:                return "?";
    }
}

/* ------------------------------------------------------------------ */
uint16_t profile_capability(void)
{
    /*
     * REG_CAPABILITY bit layout:
     *   bit0  profile selection writable
     *   bit1  profile info readable (id / version / valid / checksum)
     *   bit2  physical (row,column) address command available
     *   bit3  CUSTOM runtime table programmable
     *   bit4  per-channel polarity configurable
     *   bit5  idle pattern PROVEN to be the safe state of every channel
     *   bit6  a profile has a fully measured mapping (never set today)
     *   bit7  raw 24-bit debug pattern available
     *   bit8  mapping checksum readable
     *   bit9  profile table version readable
     *   bit10 RAW24 mask + bounded hold mode available
     *
     * NOTE ON bit10 (v1.2.1 fix): the RAW24 implementation lives in raw24.c
     * and the 0x0109/0x010A commands plus the 0x0014-0x0018 status block
     * were shipped in v1.2.0, but this function was never updated to
     * advertise it.  A bench board running 0x0103 therefore accepted RAW24
     * commands while reporting CAPABILITY without bit10, and the host tool
     * refused to use the feature.  The two must stay in step: if the RAW24
     * module is ever compiled out, this bit has to come out with it.
     */
    uint16_t cap = 0;

    cap |= (uint16_t)(1u << 0);
    cap |= (uint16_t)(1u << 1);
    cap |= (uint16_t)(1u << 2);
    cap |= (uint16_t)(1u << 3);
    cap |= (uint16_t)(1u << 4);
    cap |= (uint16_t)(1u << 7);
    cap |= (uint16_t)(1u << 8);
    cap |= (uint16_t)(1u << 9);

    /* bit10: RAW24 mask + bounded hold.  Spelled as a literal rather than
     * via modbus_slave.h's CAP_RAW24_HOLD, because profile.c must not depend
     * on the protocol layer (modbus_slave.c already includes profile.h, so
     * including it back would invert the layering).  The two values are
     * kept in step by test_capability_advertises_raw24(). */
    cap |= (uint16_t)(1u << 10);

    if (profile_idle_is_verified())
        cap |= (uint16_t)(1u << 5);
    if (s_info.valid && s_defs[s_selected].evidence == PROFILE_EV_VERIFIED)
        cap |= (uint16_t)(1u << 6);

    return cap;
}

uint8_t profile_idle_is_verified(void)
{
    /*
     * "Every bit at its idle level leaves every downstream MOS switch off"
     * has NOT been established on this board: E01 shows the N-MOS gate
     * sitting at VGS ~= 2.13 V even with the bit low, and the RP14 bias
     * network is unknown.  The firmware keeps driving the idle pattern
     * (correct by construction for the shift register) but must not
     * advertise the downstream state as verified.
     */
    return 0;
}
