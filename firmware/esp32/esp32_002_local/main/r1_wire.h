#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"

enum { R1_WIRE_MAX = 4096, R1_WIRE_ID = 32, R1_WIRE_MAX_TTL_MS = 120000 };

typedef struct {
    const char *device;
    const char *boot;
    uint32_t generation;
    const char *session;
} r1_wire_identity_t;

/* Pointers in a decoded envelope are borrowed from root until r1_wire_drop. */
typedef struct {
    cJSON *root;
    const cJSON *payload;
    r1_wire_identity_t identity;
    const char *type, *id, *correlation;
    int64_t created_ms, expires_ms;
} r1_wire_t;

bool r1_wire_hex(const char *s, size_t n);
bool r1_wire_token(const char *s, size_t n);
/* Parse one bounded UTF-8 RFC 8259 object; reject duplicate decoded keys at every depth. */
cJSON *r1_wire_json(const char *bytes, size_t len);
bool r1_wire_int(const cJSON *object, const char *key, int64_t min, int64_t max, int64_t *out);
const char *r1_wire_string(const cJSON *object, const char *key);
bool r1_wire_decode(const char *, size_t, int64_t now, r1_wire_t *);
void r1_wire_drop(r1_wire_t *);
bool r1_wire_same(const r1_wire_identity_t *, const r1_wire_identity_t *);
/* Caller keeps ownership of payload. Returns length or zero. */
size_t r1_wire_encode(char *out, size_t cap, const r1_wire_identity_t *, const char *type,
                      const char *id, const char *correlation, int64_t created_ms,
                      int64_t expires_ms, const cJSON *payload);
/* Validate fields before interpolation; output has no key or binary secret. */
size_t r1_wire_transcript(char *out, size_t cap, const r1_wire_identity_t *, const char *site,
                          const char *client_nonce, const char *server_nonce);

typedef struct { char id[37]; unsigned row, column; int64_t expires_ms; } r1_wire_command_t;
bool r1_wire_command(const r1_wire_t *, const char *site, int64_t now, r1_wire_command_t *);
bool r1_wire_uuid(const char *s);
