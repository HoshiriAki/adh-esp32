/*
 * modbus_slave.c  --  Modbus RTU slave frame handler (hardware independent)
 *
 * The only external dependencies are the abstract safety API
 * (timer_safety.h) and the mapping / profile layers (matrix_map.h,
 * profile.h, address_resolver.h, driver_map.h, output_engine.h).  All of them
 * are stubbed or linked directly in the host test build, so this file is fully
 * unit-testable without hardware.
 *
 * COMPATIBILITY RULE
 * ---------------------------------------------------------------------------
 * The shipped v1.0.1 command registers keep their exact meaning:
 *   0x0100 cell / 0x0101 row-col / 0x0102 ESTOP / 0x0103 jog / 0x0110 pulse
 * Because PROFILE_DEFAULT_ID is LEGACY_10X10, a freshly flashed board answers
 * those five registers exactly as v1.0.1 did.  Selecting a cabinet profile
 * changes what a physical coordinate MEANS; it does not change the register
 * numbers.
 *
 * MEMORY
 * ---------------------------------------------------------------------------
 * The STC8G2K48S4 has ~128 bytes of directly addressable RAM, and on this
 * board the entire baseline firmware already fills it (DSEG 124 + OSEG 6).
 * SDCC --model-small puts every function local in DSEG, so the protocol
 * handlers below keep their working variables in the 2 KB xdata instead.
 * That is safe because the whole protocol path runs from the main loop only,
 * never from an interrupt, so the scratch is never re-entered.
 */
#include "modbus_slave.h"
#include "modbus_crc.h"
#include "matrix_map.h"
#include "timer_safety.h"
#include "profile.h"
#include "address_resolver.h"
#include "driver_map.h"
#include "output_engine.h"
#include "raw24.h"

static uint8_t  s_addr;
static uint16_t s_pulse_default = BOARD_PULSE_DEFAULT_MS;

/* Reply scratch: 20 registers * 2 + 5 = 45 bytes worst case. */
#define RSP_MAX 56

/* ---- xdata scratch shared by the handlers (main-loop only) ---- */
static __xdata uint16_t s_reg;
static __xdata uint16_t s_qty;
static __xdata uint16_t s_val;
static __xdata uint16_t s_start;
static __xdata uint8_t  s_nbytes;
static __xdata uint8_t  s_result;
static __xdata uint8_t  s_exc;
static __xdata uint8_t  s_i;
static __xdata out_plan_t s_plan;

/* ------------------------------------------------------------------ */
/* Small helpers                                                      */
/* ------------------------------------------------------------------ */
static uint16_t _get_u16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void _put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFF);
}

/* Append the CRC and return the total frame length. */
static uint8_t _finish(uint8_t *rsp, uint8_t len)
{
    uint16_t crc = modbus_crc16(rsp, len);
    rsp[len]     = (uint8_t)(crc & 0xFF);
    rsp[len + 1] = (uint8_t)(crc >> 8);
    return (uint8_t)(len + 2);
}

/* Build a standard Modbus exception reply: [addr][fc|0x80][code][crc]. */
static uint8_t _exception(uint8_t *rsp, uint8_t fc, uint8_t code)
{
    rsp[0] = s_addr;
    rsp[1] = (uint8_t)(fc | 0x80);
    rsp[2] = code;
    return _finish(rsp, 3);
}

/* ------------------------------------------------------------------ */
void modbus_init(uint8_t slave_addr)
{
    s_addr = slave_addr;
    s_pulse_default = BOARD_PULSE_DEFAULT_MS;
}

uint8_t modbus_address(void)
{
    return s_addr;
}

/* ------------------------------------------------------------------ */
/* Register reads                                                     */
/* ------------------------------------------------------------------ */
static uint16_t _read_register(uint16_t reg)
{
    switch (reg) {
    case REG_STATUS: {
        uint16_t st = (uint16_t)(safety_state() & REG_STATUS_STATE_MASK);
        if (safety_wdt_reset_seen())
            st |= REG_STATUS_WDT_RESET;
        if (safety_state() == LOCK_STATE_UNLOCKING)
            st |= REG_STATUS_BUSY;
        return st;
    }
    case REG_LAST_RESULT:
        return (uint16_t)safety_last_result();
    case REG_REMAIN_MS:
        return safety_remaining_ms();
    case REG_SLAVE_ADDR:
        return (uint16_t)s_addr;
    case REG_FW_VERSION:
        return (uint16_t)BOARD_FW_VERSION;
    case REG_MODEL_CODE:
        return (uint16_t)0x0814;              /* 'ADH814E' code            */
    case REG_ROWS:
        /* Legacy board dimension, kept for v1.0.1 compatibility.  The
         * ACTIVE profile's dimensions are at REG_PROFILE_ROWS/COLS. */
        return (uint16_t)BOARD_ROWS;
    case REG_COLS:
        return (uint16_t)BOARD_COLS;
    case REG_PULSE_MAX:
        return (uint16_t)BOARD_PULSE_MAX_MS;
    case REG_PULSE_DEFAULT:
        return s_pulse_default;
    case REG_COOLDOWN_MS:
        return (uint16_t)BOARD_COOLDOWN_MS;
    case REG_UPTIME_S:
        return (uint16_t)(safety_millis() / 1000UL);
    case REG_MAP_VALID:
        /* Validity of the legacy 10x10 table, unchanged meaning. */
        return (uint16_t)(matrix_map_is_valid() ? 1 : 0);
    case REG_PROFILE_ID:
        return (uint16_t)profile_selected();
    case REG_PROFILE_VERSION:
        return (uint16_t)PROFILE_TABLE_VERSION;
    case REG_PROFILE_VALID:
        return (uint16_t)(profile_is_valid() ? 1 : 0);
    case REG_CAPABILITY:
        return profile_capability();
    case REG_PROFILE_ROWS:
        return (uint16_t)addr_rows();
    case REG_PROFILE_COLS:
        return (uint16_t)addr_cols();
    case REG_PROFILE_CHECKSUM:
        return out_mapping_checksum();
    case REG_RAW_ACTIVE:
        return (uint16_t)(raw24_active() ? 1 : 0);
    case REG_RAW_MASK_HI:
        return (uint16_t)((raw24_mask() >> 16) & 0x00FFUL);
    case REG_RAW_MASK_LO:
        return (uint16_t)(raw24_mask() & 0xFFFFUL);
    case REG_RAW_REMAIN_MS:
        return raw24_remain_ms();
    case REG_RAW_HOLD_MAX_MS:
        return raw24_hold_max_ms();
    default:
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* FC 0x03  Read Holding Registers                                    */
/* ------------------------------------------------------------------ */
static uint8_t _fc03(const uint8_t *req, uint8_t *rsp)
{
    s_start = _get_u16(&req[2]);
    s_qty   = _get_u16(&req[4]);

    if (s_qty == 0 || s_qty > REG_READ_COUNT)
        return _exception(rsp, 0x03, MODBUS_EX_ILLEGAL_VALUE);
    if ((uint32_t)s_start + s_qty > REG_READ_COUNT)
        return _exception(rsp, 0x03, MODBUS_EX_ILLEGAL_ADDRESS);

    rsp[0] = s_addr;
    rsp[1] = 0x03;
    rsp[2] = (uint8_t)(s_qty * 2);

    for (s_i = 0; s_i < (uint8_t)s_qty; s_i++)
        _put_u16(&rsp[3 + s_i * 2], _read_register((uint16_t)(s_start + s_i)));

    return _finish(rsp, (uint8_t)(3 + s_qty * 2));
}

/* ------------------------------------------------------------------ */
/* Unlock helpers -- shared by FC06 and FC10                          */
/* ------------------------------------------------------------------ */

/* Turn an output_engine result into a lock result code. */
static uint8_t _plan_to_result(uint8_t rc)
{
    switch (rc) {
    case OUT_OK:            return LOCK_RES_OK;
    case OUT_ERR_RANGE:     return LOCK_RES_RANGE;
    case OUT_ERR_PROFILE:   return LOCK_RES_MAP;
    case OUT_ERR_MAP:       return LOCK_RES_MAP;
    case OUT_ERR_POLARITY:  return LOCK_RES_MAP;
    case OUT_ERR_MULTI:     return LOCK_RES_RANGE;
    default:                return LOCK_RES_MAP;
    }
}

/* Build the plan for one physical coordinate and hand it to the safety
 * layer, which owns the hardware-timed pulse. */
static uint8_t _do_cell(uint8_t row, uint8_t col, uint16_t pulse)
{
    uint8_t rc = out_plan_cell(row, col, &s_plan);

    if (rc == OUT_ERR_BUSY)
        return LOCK_RES_BUSY;         /* RAW24 hold is active */
    if (rc != OUT_OK)
        return _plan_to_result(rc);

    /* A plan that is indistinguishable from the idle word cannot open
     * anything; treat it as a range/mapping error rather than silently
     * "succeeding" while nothing happens. */
    if (s_plan.pattern == out_idle_pattern())
        return LOCK_RES_RANGE;

    return safety_request_unlock(s_plan.pattern, pulse);
}

/* 1-based index inside the ACTIVE profile, row-major. */
static uint8_t _do_cell_index(uint16_t cell, uint16_t pulse)
{
    uint8_t rows = addr_rows();
    uint8_t cols = addr_cols();

    if (cell < 1 || cell > (uint16_t)((uint16_t)rows * (uint16_t)cols))
        return LOCK_RES_RANGE;

    return _do_cell((uint8_t)(((cell - 1) / cols) + 1),
                    (uint8_t)(((cell - 1) % cols) + 1),
                    pulse);
}

static uint8_t _do_jog(uint8_t bit_a, uint8_t bit_b)
{
    uint32_t pattern;

    /* Jog drives the chain directly, so it must respect the same exclusion
     * as the resolver path. */
    if (out_business_locked())
        return LOCK_RES_BUSY;

    if (!matrix_build_bits(bit_a, bit_b, &pattern))
        return LOCK_RES_RANGE;

    /* Jog always uses the fixed, short calibration pulse. */
    return safety_request_unlock(pattern, BOARD_JOG_PULSE_MS);
}

/* Map a safety result code onto a Modbus exception code (0 = success). */
static uint8_t _result_to_exception(uint8_t result)
{
    switch (result) {
    case LOCK_RES_OK:      return 0;
    case LOCK_RES_BUSY:    return MODBUS_EX_DEVICE_BUSY;
    case LOCK_RES_PULSE:   return MODBUS_EX_ILLEGAL_VALUE;
    case LOCK_RES_RANGE:   return MODBUS_EX_ILLEGAL_VALUE;
    case LOCK_RES_MAP:     return MODBUS_EX_DEVICE_FAILURE;
    case LOCK_RES_ABORTED: return MODBUS_EX_DEVICE_FAILURE;
    default:               return MODBUS_EX_DEVICE_FAILURE;
    }
}

/* Map a profile result code onto a Modbus exception code (0 = success). */
static uint8_t _profile_to_exception(uint8_t res)
{
    switch (res) {
    case PROFILE_RES_OK:      return 0;
    case PROFILE_RES_BAD_ID:  return MODBUS_EX_ILLEGAL_VALUE;
    case PROFILE_RES_BUSY:    return MODBUS_EX_DEVICE_BUSY;
    case PROFILE_RES_INVALID: return MODBUS_EX_DEVICE_FAILURE;
    default:                  return MODBUS_EX_DEVICE_FAILURE;
    }
}

/* Map a RAW24 result code onto a Modbus exception code (0 = success). */
static uint8_t _raw24_to_exception(uint8_t res)
{
    switch (res) {
    case RAW24_OK:        return 0;
    case RAW24_ERR_BUSY:  return MODBUS_EX_DEVICE_BUSY;
    case RAW24_ERR_MASK:  return MODBUS_EX_ILLEGAL_VALUE;
    case RAW24_ERR_HOLD:  return MODBUS_EX_ILLEGAL_VALUE;
    default:              return MODBUS_EX_DEVICE_FAILURE;
    }
}

/*
 * CONFIGURATION MUTEX
 * ---------------------------------------------------------------------------
 * Every command that MUTATES firmware state (profile selection, polarity
 * table, CUSTOM table) must be refused while a RAW24 word is held.
 *
 * Why a dedicated check is needed on top of safety_state():
 *   RAW24 holds the chain through its own countdown and does NOT move the
 *   unlock state machine, so safety_state() still reports LOCK_STATE_IDLE
 *   during a RAW24 hold.  A guard that only tests safety_state() therefore
 *   lets configuration changes through while the host is driving a
 *   diagnostic pattern.
 *
 * Why the check has to run BEFORE the mutation:
 *   v1.2.1's CMD_PROFILE_EXECUTE called profile_select() first and only hit
 *   the RAW24 test inside _do_cell().  The command returned BUSY, but the
 *   profile had already changed -- a rejected request with a side effect.
 *   These helpers are therefore called at the top of each handler, before
 *   anything is written.
 *
 * Returns 0 when the command may proceed, or MODBUS_EX_DEVICE_BUSY.
 */
static uint8_t _config_busy_exception(void)
{
    if (out_business_locked())
        return MODBUS_EX_DEVICE_BUSY;
    return 0;
}

/* ------------------------------------------------------------------ */
/* FC 0x06  Write Single Register                                     */
/* ------------------------------------------------------------------ */
static uint8_t _fc06(const uint8_t *req, uint8_t *rsp, uint8_t req_len)
{
    (void)req_len;

    s_reg = _get_u16(&req[2]);
    s_val = _get_u16(&req[4]);

    switch (s_reg) {
    case CMD_CELL:
        /* Under the default LEGACY profile this reproduces v1.0.1 cell
         * numbering exactly (1..100 over a 10x10 grid). */
        s_result = _do_cell_index(s_val, s_pulse_default);
        break;

    case CMD_ROWCOL:
        s_result = _do_cell((uint8_t)(s_val >> 8), (uint8_t)(s_val & 0xFF),
                            s_pulse_default);
        break;

    case CMD_ESTOP:
        safety_emergency_off();
        /* ESTOP must also end a RAW24 hold: the operator asked for all off,
         * and raw24_tick()'s countdown is not an acceptable answer to that. */
        raw24_release();
        s_result = LOCK_RES_OK;
        break;

    case CMD_RAW24_RELEASE:
        raw24_release();
        s_result = LOCK_RES_OK;
        break;

    case CMD_JOG:
        if (s_val >= BOARD_595_BIT_COUNT) {
            s_result = LOCK_RES_RANGE;
            break;
        }
        s_result = _do_jog((uint8_t)s_val, 0xFF);
        break;

    case CMD_PROFILE_SELECT:
        /* Refused while a RAW24 word is held: switching the addressing
         * strategy under an active diagnostic hold is meaningless. */
        if (out_business_locked()) {
            s_exc = MODBUS_EX_DEVICE_BUSY;
            return _exception(rsp, 0x06, s_exc);
        }
        s_exc = _profile_to_exception(profile_select((uint8_t)s_val));
        if (s_exc != 0)
            return _exception(rsp, 0x06, s_exc);
        s_result = LOCK_RES_OK;
        break;

    case CMD_PULSE_DEFAULT:
        if (s_val < BOARD_PULSE_MIN_MS || s_val > BOARD_PULSE_MAX_MS)
            return _exception(rsp, 0x06, MODBUS_EX_ILLEGAL_VALUE);
        s_pulse_default = s_val;
        s_result = LOCK_RES_OK;
        break;

    default:
        return _exception(rsp, 0x06, MODBUS_EX_ILLEGAL_ADDRESS);
    }

    if (s_result != LOCK_RES_OK)
        return _exception(rsp, 0x06, _result_to_exception(s_result));

    /* Normal Modbus FC06 reply is an echo of the request. */
    rsp[0] = s_addr;
    rsp[1] = 0x06;
    rsp[2] = req[2];
    rsp[3] = req[3];
    rsp[4] = req[4];
    rsp[5] = req[5];
    return _finish(rsp, 6);
}

/* ------------------------------------------------------------------ */
/* FC 0x10  Write Multiple Registers                                  */
/* ------------------------------------------------------------------ */
static uint8_t _fc10(const uint8_t *req, uint8_t *rsp, uint8_t req_len)
{
    const uint8_t *d = &req[7];

    s_reg    = _get_u16(&req[2]);
    s_qty    = _get_u16(&req[4]);
    s_nbytes = req[6];

    if (s_qty == 0 || s_qty > 6)
        return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
    if (s_nbytes != (uint8_t)(s_qty * 2))
        return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
    /* Guard against a truncated frame before touching d[]. */
    if ((uint16_t)req_len < (uint16_t)(9 + s_qty * 2))
        return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);

    switch (s_reg) {
    case CMD_CELL:
        if (s_qty == 2) {
            /* reg0 = cell (1-based in the active profile), reg1 = pulse ms */
            s_result = _do_cell_index(_get_u16(&d[0]), _get_u16(&d[2]));
        } else {
            s_result = _do_cell_index(_get_u16(&d[0]), s_pulse_default);
        }
        break;

    case CMD_ROWCOL:
        if (s_qty == 3) {
            s_result = _do_cell((uint8_t)_get_u16(&d[0]),
                                (uint8_t)_get_u16(&d[2]),
                                _get_u16(&d[4]));
        } else if (s_qty == 2) {
            s_result = _do_cell((uint8_t)_get_u16(&d[0]),
                                (uint8_t)_get_u16(&d[2]),
                                s_pulse_default);
        } else {
            s_result = LOCK_RES_RANGE;
        }
        break;

    case CMD_JOG:
        if (s_qty != 2)
            return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
        s_result = _do_jog((uint8_t)_get_u16(&d[0]),
                           (uint8_t)_get_u16(&d[2]));
        break;

    case CMD_ESTOP:
        safety_emergency_off();
        raw24_release();
        s_result = LOCK_RES_OK;
        break;

    case CMD_RAW24_APPLY:
        /*
         * FC10 qty=3: [mask_hi, mask_lo, hold_ms]  (hold_ms 0 = default)
         *
         * The full 24-bit word goes straight to the 74HC595s: no resolver,
         * no driver-map polarity, no profile.  bit=1 -> Q HIGH, bit=0 -> Q
         * LOW, literally.  Bounded hold, mutually exclusive with the
         * business output path, cleared by ESTOP.
         */
        if (s_qty != 3)
            return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
        s_exc = _raw24_to_exception(raw24_apply(
                    ((uint32_t)_get_u16(&d[0]) << 16)
                    | (uint32_t)_get_u16(&d[2]),
                    _get_u16(&d[4])));
        if (s_exc != 0)
            return _exception(rsp, 0x10, s_exc);
        s_result = LOCK_RES_OK;
        break;

    case CMD_PROFILE_EXECUTE:
        /*
         * Atomic "select this profile, then execute this physical
         * coordinate".  Provided because a plain PROFILE_SELECT followed by a
         * separate ROWCOL write has a window in which another master (or a
         * retry) can observe or change the selection.  Executing both in one
         * CRC-protected frame removes that window; the selection still only
         * changes while the output machine is IDLE.
         *
         * qty=3: [profile_id, row, col]
         * qty=4: [profile_id, row, col, pulse_ms]
         *
         * FC06 is deliberately NOT accepted on this register: a single
         * 16-bit value cannot carry a profile id and a coordinate without an
         * ambiguous packing, and ambiguity is exactly what this system must
         * not have.
         */
        if (s_qty != 3 && s_qty != 4)
            return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
        /* Must precede profile_select(): a refused request must not leave the
         * profile changed. */
        s_exc = _config_busy_exception();
        if (s_exc != 0)
            return _exception(rsp, 0x10, s_exc);
        s_exc = _profile_to_exception(profile_select((uint8_t)_get_u16(&d[0])));
        if (s_exc != 0)
            return _exception(rsp, 0x10, s_exc);
        s_result = _do_cell((uint8_t)_get_u16(&d[2]),
                            (uint8_t)_get_u16(&d[4]),
                            (s_qty == 4) ? _get_u16(&d[6]) : s_pulse_default);
        break;

    case CMD_POLARITY:
        /*
         * Configure one channel's active level.  It is folded into the live
         * mapping checksum, so a host can detect that the electrical
         * interpretation changed.  Refused while outputs are live.
         */
        if (s_qty != 2)
            return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
        if (_get_u16(&d[0]) >= BOARD_595_BIT_COUNT || _get_u16(&d[2]) > 1)
            return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
        if (safety_state() != LOCK_STATE_IDLE)
            return _exception(rsp, 0x10, MODBUS_EX_DEVICE_BUSY);
        /* Also refuse during a RAW24 hold: the state machine is still IDLE
         * then, so safety_state() alone would let the polarity table change
         * under an active diagnostic pattern. */
        s_exc = _config_busy_exception();
        if (s_exc != 0)
            return _exception(rsp, 0x10, s_exc);
        drv_set_active_level((uint8_t)_get_u16(&d[0]),
                             (uint8_t)_get_u16(&d[2]));
        profile_refresh();
        /* The ISR cut and the ESTOP path latch safety_idle_pattern(); keep it
         * in step with the polarity table that just changed. */
        safety_set_idle_pattern(out_idle_pattern());
        s_result = LOCK_RES_OK;
        break;

    case CMD_CUSTOM_SET:
        /*
         * Program one CUSTOM cell: [cell, connA, lineA, connB, lineB].
         * RAM only; lost at power-down by design.
         */
        if (s_qty != 5)
            return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
        if (safety_state() != LOCK_STATE_IDLE)
            return _exception(rsp, 0x10, MODBUS_EX_DEVICE_BUSY);
        /* Same reason as CMD_POLARITY: RAW24 holds without leaving IDLE. */
        s_exc = _config_busy_exception();
        if (s_exc != 0)
            return _exception(rsp, 0x10, s_exc);
        switch (addr_custom_set((uint8_t)_get_u16(&d[0]),
                                (uint8_t)_get_u16(&d[2]),
                                (uint8_t)_get_u16(&d[4]),
                                (uint8_t)_get_u16(&d[6]),
                                (uint8_t)_get_u16(&d[8]))) {
        case ADDR_OK:               s_result = LOCK_RES_OK;    break;
        case ADDR_ERR_CONFLICT:     s_result = LOCK_RES_MAP;   break;
        case ADDR_ERR_RANGE:        s_result = LOCK_RES_RANGE; break;
        default:                    s_result = LOCK_RES_RANGE; break;
        }
        profile_refresh();
        break;

    case CMD_RAW_PATTERN:
        /*
         * Controlled engineering debug only: drive a literal 24-bit word.
         * Rejected unless the RAW24 profile is active AND the word does not
         * energise more than two channels.
         */
        if (s_qty != 2)
            return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
        s_result = _plan_to_result(out_plan_raw(
                       ((uint32_t)_get_u16(&d[0]) << 16)
                       | (uint32_t)_get_u16(&d[2]), &s_plan));
        if (s_result == LOCK_RES_OK) {
            if (s_plan.pattern == out_idle_pattern())
                s_result = LOCK_RES_RANGE;
            else
                s_result = safety_request_unlock(s_plan.pattern,
                                                 BOARD_JOG_PULSE_MS);
        }
        break;

    default:
        return _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_ADDRESS);
    }

    if (s_result != LOCK_RES_OK)
        return _exception(rsp, 0x10, _result_to_exception(s_result));

    /* FC10 reply: addr, fc, start, qty, crc */
    rsp[0] = s_addr;
    rsp[1] = 0x10;
    rsp[2] = req[2];
    rsp[3] = req[3];
    rsp[4] = req[4];
    rsp[5] = req[5];
    return _finish(rsp, 6);
}

/* ------------------------------------------------------------------ */
uint8_t modbus_handle(const uint8_t *req, uint8_t req_len, uint8_t *rsp)
{
    uint8_t reply_len;
    uint8_t broadcast;

    if (req_len < 4)
        return 0;

    /* ---- address filter ---- */
    broadcast = (uint8_t)(req[0] == 0x00);
    if (!broadcast && req[0] != s_addr)
        return 0;

    /* ---- CRC check over everything except the two CRC bytes ---- */
    {
        uint16_t crc_rx = (uint16_t)((uint16_t)req[req_len - 2] |
                                     ((uint16_t)req[req_len - 1] << 8));
        if (crc_rx != modbus_crc16(req, (uint8_t)(req_len - 2)))
            return 0;                   /* silently drop bad frames */
    }

    switch (req[1]) {
    case 0x03:
        if (req_len != 8)
            return broadcast ? 0 : _exception(rsp, 0x03, MODBUS_EX_ILLEGAL_VALUE);
        reply_len = _fc03(req, rsp);
        break;

    case 0x06:
        if (req_len != 8)
            return broadcast ? 0 : _exception(rsp, 0x06, MODBUS_EX_ILLEGAL_VALUE);
        reply_len = _fc06(req, rsp, req_len);
        break;

    case 0x10:
        if (req_len < 9)
            return broadcast ? 0 : _exception(rsp, 0x10, MODBUS_EX_ILLEGAL_VALUE);
        reply_len = _fc10(req, rsp, req_len);
        break;

    default:
        return broadcast ? 0 : _exception(rsp, req[1], MODBUS_EX_ILLEGAL_FUNCTION);
    }

    /* A broadcast request is executed but never answered. */
    return broadcast ? 0 : reply_len;
}
