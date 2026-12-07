#include "r1_wire.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define SAFE_INTEGER INT64_C(9007199254740991)
#define UTC_FLOOR_MS INT64_C(1735689600000)
#define MAX_NODES 192u
#define MAX_DEPTH 8u

bool r1_wire_hex(const char *s, size_t n)
{
    if (!s || strlen(s) != n) return false;
    for (; *s; ++s)
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'))) return false;
    return true;
}

bool r1_wire_token(const char *s, size_t n)
{
    if (!s || !*s || strlen(s) > n) return false;
    for (; *s; ++s)
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') ||
              (*s >= 'A' && *s <= 'Z') || *s == '-' || *s == '_' || *s == '.')) return false;
    return true;
}

bool r1_wire_uuid(const char *s)
{
    if (!s || strlen(s) != 36) return false;
    for (unsigned i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (s[i] != '-') return false; }
        else if (!((s[i] >= 'a' && s[i] <= 'f') || (s[i] >= '0' && s[i] <= '9'))) return false;
    }
    return true;
}

typedef struct { const unsigned char *p, *end; unsigned nodes; } scan_t;
static unsigned peek(const scan_t *s) { return s->p == s->end ? 0 : *s->p; }
static bool take(scan_t *s, unsigned c) { if (peek(s) != c) return false; ++s->p; return true; }
static void space(scan_t *s)
{
    for (unsigned c = peek(s); c == ' ' || c == '\n' || c == '\r' || c == '\t'; c = peek(s)) ++s->p;
}
static bool digit(unsigned c) { return c >= '0' && c <= '9'; }

static bool utf8(scan_t *s, unsigned a)
{
    if (a < 128) return true;
    unsigned extra, low = 0x80, high = 0xbf;
    if (a >= 0xc2 && a <= 0xdf) extra = 1;
    else if (a >= 0xe0 && a <= 0xef) {
        extra = 2; if (a == 0xe0) low = 0xa0; if (a == 0xed) high = 0x9f;
    } else if (a >= 0xf0 && a <= 0xf4) {
        extra = 3; if (a == 0xf0) low = 0x90; if (a == 0xf4) high = 0x8f;
    } else return false;
    if (peek(s) < low || peek(s) > high) return false;
    ++s->p;
    while (--extra) { if (peek(s) < 0x80 || peek(s) > 0xbf) return false; ++s->p; }
    return true;
}

static bool string(scan_t *s)
{
    if (!take(s, '"')) return false;
    while (s->p < s->end) {
        unsigned c = *s->p++;
        if (c == '"') return true;
        if (c < 0x20) return false;
        if (c != '\\') { if (!utf8(s, c)) return false; continue; }
        if (take(s, 'u')) {
            unsigned cp = 0;
            for (unsigned i=0; i<4; ++i) {
                c=peek(s);
                if (digit(c)) c -= '0';
                else if (c >= 'a' && c <= 'f') c -= 'a' - 10;
                else if (c >= 'A' && c <= 'F') c -= 'A' - 10;
                else return false;
                cp=(cp << 4) | c; ++s->p;
            }
            /* cJSON checks escaped surrogate pairing. NUL is never a wire string. */
            if (!cp) return false;
        } else {
            c=peek(s);
            if (!c || !strchr("\"\\/bfnrt", (int)c)) return false;
            ++s->p;
        }
    }
    return false;
}

static bool number(scan_t *s)
{
    (void)take(s, '-');
    if (!take(s, '0')) {
        if (!digit(peek(s))) return false;
        do { ++s->p; } while (digit(peek(s)));
    }
    if (take(s, '.')) {
        if (!digit(peek(s))) return false;
        do { ++s->p; } while (digit(peek(s)));
    }
    if (take(s, 'e') || take(s, 'E')) {
        if (!take(s, '+')) (void)take(s, '-');
        if (!digit(peek(s))) return false;
        do { ++s->p; } while (digit(peek(s)));
    }
    return true;
}

static bool value(scan_t *, unsigned);
static bool sequence(scan_t *s, bool object, unsigned depth)
{
    if (depth > MAX_DEPTH) return false;
    unsigned end = object ? '}' : ']';
    space(s);
    if (take(s, end)) return true;
    for (;;) {
        if (object) { if (!string(s)) return false; space(s); if (!take(s, ':')) return false; space(s); }
        if (!value(s, depth)) return false;
        space(s);
        if (take(s, end)) return true;
        if (!take(s, ',')) return false;
        space(s);
    }
}

static bool value(scan_t *s, unsigned depth)
{
    if (++s->nodes > MAX_NODES) return false;
    if (take(s, '{')) return sequence(s, true, depth + 1);
    if (take(s, '[')) return sequence(s, false, depth + 1);
    unsigned c = peek(s);
    if (c == '"') return string(s);
    if (digit(c) || c == '-') return number(s);
    const char *literal = c == 't' ? "true" : c == 'f' ? "false" : c == 'n' ? "null" : NULL;
    if (!literal) return false;
    for (; *literal; ++literal) if (!take(s, (unsigned char)*literal)) return false;
    return true;
}

static bool unique(const cJSON *node)
{
    if (cJSON_IsNumber(node) && !(node->valuedouble >= -SAFE_INTEGER && node->valuedouble <= SAFE_INTEGER)) return false;
    bool object = cJSON_IsObject(node);
    for (const cJSON *x = node->child; x; x = x->next) {
        if (object) for (const cJSON *y = x->next; y; y = y->next)
            if (!strcmp(x->string, y->string)) return false;
        if (!unique(x)) return false;
    }
    return true;
}

cJSON *r1_wire_json(const char *bytes, size_t len)
{
    if (!bytes || !len || len > R1_WIRE_MAX || memchr(bytes, '\0', len)) return NULL;
    scan_t s = {.p=(const unsigned char *)bytes,.end=(const unsigned char *)bytes+len};
    space(&s);
    if (peek(&s) != '{' || !value(&s, 0)) return NULL;
    space(&s);
    if (s.p != s.end) return NULL;
    cJSON *root = cJSON_ParseWithLength(bytes, len);
    if (!root || !unique(root)) { cJSON_Delete(root); return NULL; }
    return root;
}

bool r1_wire_int(const cJSON *object, const char *key, int64_t min, int64_t max, int64_t *out)
{
    if (min < -SAFE_INTEGER || max > SAFE_INTEGER || !out) return false;
    const cJSON *node = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(node) || !(node->valuedouble >= (double)min && node->valuedouble <= (double)max)) return false;
    const int64_t n = (int64_t)node->valuedouble;
    if ((double)n != node->valuedouble) return false;
    *out = n;
    return true;
}

const char *r1_wire_string(const cJSON *object, const char *key)
{ return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, key)); }

static bool identity_ok(const r1_wire_identity_t *i, const char *type)
{
    return i && r1_wire_token(i->device, 64) && r1_wire_hex(i->boot, 32) && i->generation && i->session &&
        (!strcmp(type, "HELLO") ? !i->session[0] : r1_wire_hex(i->session, 32));
}

bool r1_wire_decode(const char *buf, size_t len, int64_t now, r1_wire_t *out)
{
    if (!out || now < UTC_FLOOR_MS || now > SAFE_INTEGER - R1_WIRE_MAX_TTL_MS) return false;
    *out = (r1_wire_t){0};
    cJSON *root = r1_wire_json(buf, len);
    if (!root) return false;
    r1_wire_t m = {.root=root,
        .type=r1_wire_string(root,"type"),.id=r1_wire_string(root,"id"),
        .correlation=r1_wire_string(root,"correlationId"),
        .identity={.device=r1_wire_string(root,"deviceId"),.boot=r1_wire_string(root,"bootId"),
                   .session=r1_wire_string(root,"sessionId")},
        .payload=cJSON_GetObjectItemCaseSensitive(root,"payload")};
    int64_t version, gen;
    if (cJSON_GetArraySize(root) != 11 || !r1_wire_int(root,"v",2,2,&version) ||
        !r1_wire_token(m.type,32) || !r1_wire_hex(m.id,32) || !m.correlation ||
        (*m.correlation && !r1_wire_hex(m.correlation,32)) ||
        !r1_wire_int(root,"generation",1,UINT32_MAX,&gen) ||
        !r1_wire_int(root,"createdAtMs",UTC_FLOOR_MS,now+5000,&m.created_ms) ||
        !r1_wire_int(root,"expiresAtMs",now+1,now+R1_WIRE_MAX_TTL_MS,&m.expires_ms) ||
        m.created_ms >= m.expires_ms || m.expires_ms-m.created_ms > R1_WIRE_MAX_TTL_MS ||
        !cJSON_IsObject(m.payload)) goto reject;
    m.identity.generation=(uint32_t)gen;
    if (!identity_ok(&m.identity,m.type)) goto reject;
    *out=m;
    return true;
reject:
    cJSON_Delete(root);
    return false;
}

void r1_wire_drop(r1_wire_t *m) { cJSON_Delete(m->root); *m=(r1_wire_t){0}; }

bool r1_wire_same(const r1_wire_identity_t *a,const r1_wire_identity_t *b)
{
    return a && b && a->device && b->device && a->boot && b->boot && a->session && b->session &&
        a->generation==b->generation && !strcmp(a->device,b->device) && !strcmp(a->boot,b->boot) && !strcmp(a->session,b->session);
}

size_t r1_wire_encode(char *out, size_t cap, const r1_wire_identity_t *i, const char *type,
                      const char *id, const char *correlation, int64_t created, int64_t expires, const cJSON *payload)
{
    if (!out || cap < 2 || cap > R1_WIRE_MAX+1 || !r1_wire_token(type,32) || !identity_ok(i,type) ||
        !r1_wire_hex(id,32) || !correlation || (*correlation && !r1_wire_hex(correlation,32)) ||
        created < UTC_FLOOR_MS || expires > SAFE_INTEGER || expires<=created || expires-created>R1_WIRE_MAX_TTL_MS ||
        !cJSON_IsObject(payload)) return 0;
    cJSON *root = cJSON_CreateObject();
    if (!root) return 0;
    bool ok = cJSON_AddNumberToObject(root,"v",2) && cJSON_AddStringToObject(root,"type",type) &&
        cJSON_AddStringToObject(root,"id",id) && cJSON_AddStringToObject(root,"deviceId",i->device) &&
        cJSON_AddStringToObject(root,"bootId",i->boot) && cJSON_AddNumberToObject(root,"generation",i->generation) &&
        cJSON_AddStringToObject(root,"sessionId",i->session) && cJSON_AddNumberToObject(root,"createdAtMs",(double)created) &&
        cJSON_AddNumberToObject(root,"expiresAtMs",(double)expires) && cJSON_AddStringToObject(root,"correlationId",correlation) &&
        cJSON_AddItemReferenceToObject(root,"payload",(cJSON *)payload) &&
        cJSON_PrintPreallocated(root,out,(int)cap,false);
    cJSON_Delete(root);
    return ok ? strlen(out) : 0;
}

size_t r1_wire_transcript(char *out, size_t cap, const r1_wire_identity_t *i, const char *site,
                          const char *client_nonce, const char *server_nonce)
{
    if (!out || !cap || !identity_ok(i,"AUTH_PROOF") || !r1_wire_token(site,32) ||
        !r1_wire_hex(client_nonce,32) || !r1_wire_hex(server_nonce,32)) return 0;
    int n=snprintf(out,cap,"adh-wss-v2\n%s\n%s\n%s\n%" PRIu32 "\n%s\n%s\n%s\n",
                   i->device,site,i->boot,i->generation,i->session,client_nonce,server_nonce);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

bool r1_wire_command(const r1_wire_t *m,const char *site,int64_t now,r1_wire_command_t *out)
{
    if (!m || !m->type || strcmp(m->type,"COMMAND_DELIVERY") || !out || !site ||
        now < UTC_FLOOR_MS || now > SAFE_INTEGER-17000 || cJSON_GetArraySize(m->payload)!=8) return false;
    const cJSON *p=m->payload;
    const char *id=r1_wire_string(p,"commandId"), *key=r1_wire_string(p,"idempotencyKey");
    const char *got_site=r1_wire_string(p,"siteId"), *mapping=r1_wire_string(p,"mappingVersion");
    int64_t row,col,hold,expiry;
    if (!r1_wire_uuid(id) || !key || strcmp(key,id) || !got_site || strcmp(got_site,site) || !mapping || strcmp(mapping,"E100") ||
        !r1_wire_int(p,"row",1,10,&row) || !r1_wire_int(p,"column",1,4,&col) ||
        !r1_wire_int(p,"holdMs",200,200,&hold) || !r1_wire_int(p,"expiresAtMs",now+1,now+17000,&expiry) ||
        expiry>m->expires_ms) return false;
    *out=(r1_wire_command_t){.row=(unsigned)row,.column=(unsigned)col,.expires_ms=expiry};
    memcpy(out->id,id,sizeof out->id);
    return true;
}
