/*
 * profile.h  --  multi-profile addressing strategy (Profile Manager)
 *
 * LAYERING (see docs/HARDWARE_MAPPING.md)
 * ---------------------------------------------------------------------------
 *   modbus_slave.c      protocol dispatcher      -- never maps anything
 *   profile.c           profile manager          -- WHICH strategy is active
 *   address_resolver.c  physical mapping layer   -- (row,col) -> (line A,B)
 *   driver_map.c        driver mapping layer     -- line -> 595 bit + level
 *   output_engine.c     24-bit pattern builder   -- one intersection at a time
 *   hc595_matrix.c      shift register driver
 *
 * The point of this split is that a NEW measurement only ever rewrites table
 * data (board_config.h / address_resolver.c), never the algorithms below it.
 *
 * SAFETY CONTRACT
 * ---------------------------------------------------------------------------
 *   * Exactly one profile is selected at a time; there is no "all profiles
 *     at once" state.
 *   * The profile may only be changed while the output machine is IDLE.
 *     A change while a pulse or the post-pulse cooldown is running is
 *     refused with PROFILE_RES_BUSY.
 *   * The selection is RAM only.  After a power cycle the firmware returns
 *     to PROFILE_DEFAULT_ID.  There is deliberately no EEPROM persistence:
 *     a mapping that has not been verified must not survive a reboot.
 */
#ifndef PROFILE_H
#define PROFILE_H

#include <stdint.h>
#include "board_config.h"

/* ------------------------------------------------------------------ */
/* Profile identifiers                                                */
/* ------------------------------------------------------------------ */
#define PROFILE_ID_RAW24     0   /* raw 24-bit debugging: 1 row x 24 bits */
#define PROFILE_ID_LEGACY    1   /* existing 10x10 board assumption        */
#define PROFILE_ID_PAIR      2   /* 10x4 cabinet, two rows per 8-slot unit */
#define PROFILE_ID_COLUMN    3   /* 10x4 cabinet, column-major wire order  */
#define PROFILE_ID_CUSTOM    4   /* operator-defined 10x4 table            */
#define PROFILE_COUNT        5

/* Power-on profile.  LEGACY keeps a freshly flashed board bit-for-bit
 * compatible with the v1.0.1 release behaviour. */
#define PROFILE_DEFAULT_ID   PROFILE_ID_LEGACY

/* Version of the profile *table layout* (not of the firmware release).
 * Bump when the meaning of any table entry changes. */
#define PROFILE_TABLE_VERSION  1

/* ------------------------------------------------------------------ */
/* Profile flags                                                      */
/* ------------------------------------------------------------------ */
/* The profile drives raw shift-register bits instead of cabinet lines.
 * Engineering/calibration only -- never a production unlock interface. */
#define PROFILE_FLAG_RAW_BITS     0x01
/* The profile addresses the cabinet 10x4 physical layout. */
#define PROFILE_FLAG_CABINET      0x02
/* The mapping can be rewritten at run time over RS485 (RAM only). */
#define PROFILE_FLAG_RUNTIME_MAP  0x04
/* At least one table entry of this profile has real measurement behind it. */
#define PROFILE_FLAG_MEASURED     0x08

/* ------------------------------------------------------------------ */
/* Evidence level (mirrors section 8.4 of the engineering brief)       */
/* ------------------------------------------------------------------ */
#define PROFILE_EV_NONE         0   /* no evidence at all                 */
#define PROFILE_EV_INFERRED     1   /* inferred from cabinet wiring       */
#define PROFILE_EV_PARTIAL      2   /* at least one measured end point    */
#define PROFILE_EV_VERIFIED     3   /* every cell measured                */

/* ------------------------------------------------------------------ */
/* Result codes                                                       */
/* ------------------------------------------------------------------ */
#define PROFILE_RES_OK          0
#define PROFILE_RES_BAD_ID      1   /* unknown profile id                 */
#define PROFILE_RES_BUSY        2   /* outputs are live / cooling         */
#define PROFILE_RES_INVALID     3   /* mapping table inconsistent         */

/* ------------------------------------------------------------------ */
/* Live description of the selected profile                           */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t  id;
    uint8_t  version;
    uint8_t  rows;       /* physical rows                        */
    uint8_t  cols;       /* physical columns                     */
    uint8_t  flags;
    uint8_t  evidence;
    uint16_t checksum;   /* mapping digest, see profile_checksum() */
    uint8_t  valid;      /* 1 = every cell resolves consistently  */
} profile_info_t;

/* Configure the module and select PROFILE_DEFAULT_ID.
 * Must run after hc595_init_off() and before modbus_init(). */
void profile_init(void);

/** Select a profile.  Refuses while the output machine is not IDLE. */
uint8_t profile_select(uint8_t id);

/** @return the selected profile id (0..PROFILE_COUNT-1). */
uint8_t profile_selected(void);

/** @return 1 if the selected profile's mapping is self-consistent. */
uint8_t profile_is_valid(void);

/** @return 1 if `id` is a known profile id. */
uint8_t profile_exists(uint8_t id);

/** Fill `out` for the selected profile. */
void profile_describe(profile_info_t *out);

/** @return the __code name string of a profile ("RAW24", ...). */
const char *profile_name(uint8_t id);

/** @return the capability bitmap reported at REG_CAPABILITY. */
uint16_t profile_capability(void);

/**
 * True when the all-zero 595 word has been PROVEN to leave every downstream
 * MOS switch off.  Currently 0: the gate bias network (RP14) is unmeasured,
 * so "595 all zero" remains an assumption.  See docs/FIRMWARE_REVIEW.md.
 */
uint8_t profile_idle_is_verified(void);

/** Recompute the validity flag / checksum of the selected profile.
 *  Called after any run-time mapping change. */
void profile_refresh(void);

#endif /* PROFILE_H */
