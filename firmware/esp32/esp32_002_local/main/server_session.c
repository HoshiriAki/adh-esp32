#include "server_session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "config_store.h"
#include "erp_gateway.h"
#include "erp_https.h"
#include "network_manager.h"
#include "telemetry.h"
#include "wifi_link.h"
#include "esp_app_desc.h"
#include "runtime_random.h"
#include "esp_timer.h"
#include "event_journal.h"
#include "runtime_events.h"
#include "esp_log.h"
#include "nvs.h"

/* The network worker owns both contexts. Candidate exchange never modifies the
 * active authorization context; physical guards run in this same worker. */
typedef struct {
    uint32_t epoch;
    char nonce[33], id[65];
    bool hello, ready;
    unsigned reported_adh;
    int64_t valid_until, report_at;
} session_t;
static session_t active;
static char device_id[65], model[49], hw_rev[33], boot_id[33];
static uint8_t protocol = 1;

static bool identifier(const char *s, size_t cap)
{
    if (!s || !*s || strlen(s) >= cap) return false;
    for (; *s; ++s) if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
        (*s >= '0' && *s <= '9') || *s == '-' || *s == '_' || *s == '.')) return false;
    return true;
}
static esp_err_t random_id(char out[33])
{
    unsigned char random[16];
    esp_err_t e = runtime_random_fill(random, sizeof random);
    if (e != ESP_OK) { active.ready = false; network_manager_invalidate(); return e; }
    for (unsigned i = 0; i < sizeof random; ++i) snprintf(out + 2*i, 3, "%02x", random[i]);
    return ESP_OK;
}
static const cJSON *member(const cJSON *o, const char *name)
{
    const cJSON *found = NULL, *p;
    if (!cJSON_IsObject(o)) return NULL;
    cJSON_ArrayForEach(p, o) if (p->string && !strcmp(p->string, name)) { if (found) return NULL; found = p; }
    return found;
}
static bool equals(const cJSON *o, const char *key, const char *value)
{
    const char *s = cJSON_GetStringValue(member(o, key));
    return s && !strcmp(s, value);
}
static cJSON *parse(const char *s)
{
    unsigned depth = 0; bool quoted = false;
    for (const char *p = s; *p; ++p) {
        if (quoted && *p == '\\') { if (!p[1] || !strncmp(p + 1, "u0000", 5)) return NULL; ++p; }
        else if (*p == '"') quoted = !quoted;
        else if (!quoted && (*p == '{' || *p == '[')) { if (++depth > 8) return NULL; }
        else if (!quoted && (*p == '}' || *p == ']')) { if (!depth) return NULL; --depth; }
    }
    return cJSON_ParseWithOpts(s, NULL, true);
}
static esp_err_t reset(session_t *s, uint32_t epoch)
{
    memset(s, 0, sizeof *s); s->epoch = epoch;
    esp_err_t e = random_id(s->nonce);
    if (e == ESP_OK && !boot_id[0]) e = random_id(boot_id);
    return e;
}
esp_err_t server_session_init(void)
{
    memset(&active, 0, sizeof active); protocol = 1;
    size_t n = sizeof device_id;
    esp_err_t e = config_store_get_u8("device_cfg", "protocol", &protocol);
    if (e == ESP_ERR_NVS_NOT_FOUND) protocol = 1;
    else if (e != ESP_OK) return e;
    if (protocol > 1) return ESP_ERR_INVALID_ARG;
    if (protocol == 0) return ESP_OK; /* Explicit migration only, never fallback. */
    e = config_store_get_str("device_cfg", "device_id", device_id, &n);
    n = sizeof model;
    if (e == ESP_OK) e = config_store_get_str("device_cfg", "model", model, &n);
    n = sizeof hw_rev;
    if (e == ESP_OK) e = config_store_get_str("device_cfg", "hw_rev", hw_rev, &n);
    if (e != ESP_OK) return e;
    return identifier(device_id, sizeof device_id) && identifier(model, sizeof model) && identifier(hw_rev, sizeof hw_rev) ? ESP_OK : ESP_ERR_INVALID_ARG;
}
uint32_t server_session_generation(void) { return active.epoch; }
const char *server_session_id(void) { return active.id; }
bool server_session_ready(void)
{
    return active.ready && network_manager_is_current(active.epoch) && esp_timer_get_time() < active.valid_until;
}
bool server_session_command_allowed(uint32_t generation) { return generation == active.epoch && server_session_ready(); }
bool server_session_legacy_mode(void) { return protocol == 0; }
void server_session_legacy_response(uint32_t generation)
{
    if (protocol == 0 && generation == active.epoch && network_manager_is_current(generation)) {
        active.valid_until = esp_timer_get_time() + 30000000; active.ready = true;
        network_manager_server_result(generation, true);
    }
}
esp_err_t server_session_post(const char *operation, const char *json, char *response, unsigned capacity)
{
    return erp_gateway_device_post(operation, json, response, capacity);
}
/* One codec for active and independent candidate phases. Only successful ACKs
 * mutate the supplied context. Candidate request failures do not revoke active. */
static esp_err_t exchange(session_t *s, bool online, bool qualified, bool busy, bool candidate)
{
    bool hello = !s->hello;
    char request_id[33];
    esp_err_t random_error = random_id(request_id);
    if (random_error != ESP_OK) return random_error;
    cJSON *body = cJSON_CreateObject();
    if (!body) return ESP_ERR_NO_MEM;
    cJSON_AddNumberToObject(body, "version", 1);
    cJSON_AddStringToObject(body, "type", hello ? "DEVICE_HELLO" : "DEVICE_SESSION_REPORT");
    cJSON_AddStringToObject(body, "deviceId", device_id);
    cJSON_AddStringToObject(body, "bootId", boot_id);
    cJSON_AddNumberToObject(body, "generation", s->epoch);
    cJSON_AddStringToObject(body, "sessionNonce", s->nonce);
    cJSON_AddStringToObject(body, "requestId", request_id);
    if (hello) {
        cJSON_AddStringToObject(body, "model", model); cJSON_AddStringToObject(body, "hwRev", hw_rev);
        cJSON_AddStringToObject(body, "firmwareVersion", esp_app_get_description()->version);
        cJSON *caps = cJSON_AddArrayToObject(body, "capabilities");
        if (caps) { cJSON_AddItemToArray(caps, cJSON_CreateString("erp-e100")); cJSON_AddItemToArray(caps, cJSON_CreateString("events-v1")); }
    } else {
        cJSON_AddStringToObject(body, "sessionId", s->id);
        char snapshot[1536];
        esp_err_t e = telemetry_snapshot(snapshot, sizeof snapshot, candidate ? NETWORK_WIFI : network_manager_transport());
        cJSON *status = e == ESP_OK ? parse(snapshot) : NULL;
        if (!status) { cJSON_Delete(body); return e != ESP_OK ? e : ESP_ERR_NO_MEM; }
        /* Compatibility wrapper is copied from the SAME frozen authoritative
         * snapshot, never a separately cached competing ADH status. */
        cJSON *adh = cJSON_Duplicate(member(status, "adh"), true);
        if (!adh) { cJSON_Delete(status); cJSON_Delete(body); return ESP_ERR_NO_MEM; }
        cJSON_AddItemToObject(body, "adh", adh);
        cJSON_AddItemToObject(body, "status", status);
    }
    char *json = cJSON_PrintUnformatted(body); cJSON_Delete(body);
    if (!json) return ESP_ERR_NO_MEM;
    char response[1536];
    esp_err_t e = strlen(json) < 2048 ? erp_gateway_device_post_via(hello ? "session/bootstrap" : "session/ready", json,
        response, sizeof response, candidate ? https_post : network_manager_post) : ESP_ERR_INVALID_SIZE;
    free(json);
    cJSON *ack = e == ESP_OK ? parse(response) : NULL;
    const cJSON *v = member(ack, "version"), *g = member(ack, "generation"), *lease = member(ack, "leaseMs");
    const char *sid = cJSON_GetStringValue(member(ack, "sessionId"));
    bool good = cJSON_IsNumber(v) && v->valuedouble == 1 && cJSON_IsNumber(g) && g->valuedouble == s->epoch &&
        equals(ack, "type", hello ? "SERVER_HELLO_ACK" : "SERVER_REPORT_ACK") && equals(ack, "deviceId", device_id) &&
        equals(ack, "bootId", boot_id) && equals(ack, "requestId", request_id) && equals(ack, "sessionNonce", s->nonce) &&
        identifier(sid, sizeof s->id) && network_manager_is_current(s->epoch);
    if (!hello) good = good && !strcmp(sid ? sid : "", s->id) && cJSON_IsNumber(lease) &&
        lease->valuedouble >= 5000 && lease->valuedouble <= 120000 && (int)lease->valuedouble == lease->valuedouble;
    if (good && hello) { strcpy(s->id, sid); s->hello = true; }
    else if (good) {
        s->valid_until = esp_timer_get_time() + (int64_t)lease->valuedouble * 1000;
        s->report_at = esp_timer_get_time() + (int64_t)lease->valuedouble * 500;
        s->ready = true;
        s->reported_adh = (online ? 1u : 0u) | (qualified ? 2u : 0u) | (busy ? 4u : 0u);
    }
    cJSON_Delete(ack);
    return good ? ESP_OK : e != ESP_OK ? e : ESP_ERR_INVALID_RESPONSE;
}
esp_err_t server_session_tick(bool online, bool qualified, bool busy)
{
    network_manager_refresh();
    uint32_t generation = network_manager_generation();
    if (!network_manager_is_current(generation)) { active.ready = false; return ESP_ERR_INVALID_STATE; }
    if (active.epoch != generation) {
        esp_err_t e = reset(&active, generation);
        if (e != ESP_OK) return e;
    }
    int64_t now = esp_timer_get_time();
    if (active.ready && now >= active.valid_until) {
        network_manager_invalidate();
        esp_err_t e = reset(&active, network_manager_generation());
        if (e != ESP_OK) return e;
    }
    if (protocol == 0) return ESP_OK; /* Only a real ERP response enables legacy. */
    if (network_manager_wifi_recovery_due()) {
        session_t candidate;
        uint32_t candidate_wifi_epoch = wifi_link_session();
        esp_err_t e = reset(&candidate, active.epoch);
        if (e != ESP_OK) { active.ready = false; network_manager_invalidate(); return e; }
        e = exchange(&candidate, online, qualified, busy, true);
        if (e == ESP_OK) e = exchange(&candidate, online, qualified, busy, true);
        if (e == ESP_OK && candidate.ready && candidate_wifi_epoch && candidate_wifi_epoch == wifi_link_session() && network_manager_is_current(candidate.epoch)) {
            /* Both WiFi ACKs succeeded while active cellular was untouched. Cut
             * over now, invalidate old commands, and establish a fresh epoch. */
            network_manager_confirm_wifi_recovery();
            e = reset(&active, network_manager_generation());
            if (e != ESP_OK) return e;
        } else network_manager_defer_wifi_recovery();
    }
    unsigned adh_bits = (online ? 1u : 0u) | (qualified ? 2u : 0u) | (busy ? 4u : 0u);
    if (active.ready && active.reported_adh == adh_bits && esp_timer_get_time() < active.report_at && server_session_ready()) return ESP_OK;
    network_manager_handshaking();
    bool was_ready = active.ready, was_hello = active.hello;
    esp_err_t e = exchange(&active, online, qualified, busy, false);
    if (e != ESP_OK) { active.ready = false; network_manager_server_result(active.epoch, false); return e; }
    if (active.ready) network_manager_server_result(active.epoch, true);
    if ((!was_ready && active.ready) || (!was_hello && active.hello)) {
        const char *event = active.ready ? "{\"phase\":\"report_ack\",\"serverOnline\":true}" : "{\"phase\":\"hello_ack\"}";
        esp_err_t event_error = event_journal_submit(RUNTIME_EVENT_SESSION, event, strlen(event), esp_timer_get_time()/1000);
        if (event_error != ESP_OK) ESP_LOGW("session", "event staging failed: %d", event_error);
    }
    return ESP_OK;
}
