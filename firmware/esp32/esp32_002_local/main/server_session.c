#include "server_session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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
#if CONFIG_CAB_ETHERNET_W5500
#include "ethernet_link.h"
#endif
/* Prospective generation is not published until both candidate ACKs passed. */
typedef struct { uint32_t base_generation, link_epoch; } ethernet_candidate_t;
static bool ethernet_candidate_current(const ethernet_candidate_t *p)
{
#if CONFIG_CAB_ETHERNET_W5500
    return network_manager_is_current(p->base_generation) && p->link_epoch &&
        p->link_epoch == ethernet_link_session();
#else
    (void)p; return false;
#endif
}
static char device_id[65], model[49], hw_rev[33], boot_id[33];
static uint8_t protocol = 1;

static bool identifier(const char *s, size_t cap)
{
    if (!s || !*s || strlen(s) >= cap) return false;
    for (; *s; ++s) if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
        (*s >= '0' && *s <= '9') || *s == '-' || *s == '_' || *s == '.')) return false;
    return true;
}
static esp_err_t random_id_raw(char out[33])
{
    unsigned char random[16];
    esp_err_t e = runtime_random_fill(random, sizeof random);
    if (e != ESP_OK) return e;
    for (unsigned i = 0; i < sizeof random; ++i) snprintf(out + 2*i, 3, "%02x", random[i]);
    return ESP_OK;
}
/* One boot identity shared by normal, recovery and provisioning sessions.
 * Lazy generation also supports setup/lab before normal ERP initialization.
 * Raw RNG failure here must not revoke an unrelated active authorization. */
static esp_err_t ensure_boot_id(void)
{
    return boot_id[0] ? ESP_OK : random_id_raw(boot_id);
}
static esp_err_t random_id(char out[33])
{
    esp_err_t e = random_id_raw(out);
    if (e != ESP_OK) { active.ready = false; network_manager_invalidate(); }
    return e;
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
    if (e == ESP_OK) {
        e = ensure_boot_id();
        if (e != ESP_OK) { active.ready = false; network_manager_invalidate(); }
    }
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
    if (protocol == 0) return ensure_boot_id(); /* Explicit migration only, never fallback. */
    e = config_store_get_str("device_cfg", "device_id", device_id, &n);
    n = sizeof model;
    if (e == ESP_OK) e = config_store_get_str("device_cfg", "model", model, &n);
    n = sizeof hw_rev;
    if (e == ESP_OK) e = config_store_get_str("device_cfg", "hw_rev", hw_rev, &n);
    if (e != ESP_OK) return e;
    /* Persisted identity strings are validated by Config Store on load/commit. */
    return ensure_boot_id();
}
uint32_t server_session_generation(void) { return active.epoch; }
const char *server_session_id(void) { return active.id; }
bool server_session_ready(void)
{
    return active.ready && network_manager_is_current(active.epoch) && esp_timer_get_time() < active.valid_until;
}
#if CONFIG_CAB_ETHERNET_ONLY
int64_t server_session_retry_until(uint32_t generation)
{
    return protocol == 1 && generation == active.epoch && server_session_ready() ? active.valid_until : 0;
}
#endif
bool server_session_command_allowed(uint32_t generation) { return generation == active.epoch && server_session_ready(); }
bool server_session_legacy_mode(void) { return protocol == 0; }
void server_session_poll_response(uint32_t generation)
{
    if (generation != active.epoch) return;
    if (protocol != 0) {
        /* A validated poll on an authenticated lease proves reachability.
         * Only a valid session report may extend that lease. */
        if (server_session_ready()) (void)network_manager_server_result(generation, true);
        return;
    }
    if (network_manager_server_result(generation, true)) {
        active.valid_until = esp_timer_get_time() + 30000000;
        active.ready = true;
    }
}
esp_err_t server_session_post(const char *operation, const char *json, char *response, unsigned capacity)
{
    return erp_gateway_device_post(operation, json, response, capacity);
}
/* One codec for active and independent candidate phases. Only successful ACKs
 * mutate the supplied context. Candidate request failures do not revoke active. */
typedef struct {
    const char *origin, *authorization;
    uint32_t wifi_epoch;
    server_provision_result_t *result;
} probe_context_t;
static bool probe_current(const probe_context_t *p)
{
    return p->wifi_epoch && wifi_link_session() == p->wifi_epoch;
}
static esp_err_t probe_post(probe_context_t *p, const char *operation, const char *json,
                             char *response, size_t capacity)
{
    server_provision_result_t *r = p->result;
    if (!probe_current(p)) { r->tls = PROVISION_CHECK_FAIL; r->layer = PROVISION_ERROR_WIFI_EPOCH; return ESP_ERR_INVALID_STATE; }
    char url[192];
    int n = snprintf(url, sizeof url, "%s/api/device/v1/%s", p->origin, operation);
    if (n < 0 || n >= (int)sizeof url) return ESP_ERR_INVALID_SIZE;
    https_diagnostics_t d = {0};
    r->tls = PROVISION_CHECK_PENDING;
    esp_err_t e = https_post_diagnosed(url, json, p->authorization, response, capacity, &r->http_status, &d);
    if (!probe_current(p)) { r->tls = PROVISION_CHECK_FAIL; r->layer = PROVISION_ERROR_WIFI_EPOCH; return ESP_ERR_INVALID_STATE; }
    if (d.dns_error != ESP_OK) {
        r->dns = PROVISION_CHECK_FAIL; r->tls = PROVISION_CHECK_NOT_RUN;
        r->layer = PROVISION_ERROR_DNS; return d.dns_error;
    }
    if (r->http_status == 401 || r->http_status == 403) r->auth = PROVISION_CHECK_FAIL;
    if (e != ESP_OK || !d.connected || d.certificate_flags || d.tls_error) {
        r->tls = PROVISION_CHECK_FAIL;
        r->layer = d.certificate_flags ? PROVISION_ERROR_TLS_CERTIFICATE : PROVISION_ERROR_TLS_NOT_VERIFIED;
        return e != ESP_OK ? e : ESP_ERR_INVALID_RESPONSE;
    }
    r->tls = PROVISION_CHECK_PASS;
    if (r->http_status == 401 || r->http_status == 403) {
        r->auth = PROVISION_CHECK_FAIL; r->layer = PROVISION_ERROR_AUTH;
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (r->http_status != 200) { r->layer = PROVISION_ERROR_HTTP; return ESP_ERR_INVALID_RESPONSE; }
    return ESP_OK;
}
static esp_err_t exchange_with(session_t *s, bool online, bool qualified, bool busy, bool candidate,
    const char *device_id, const char *model, const char *hw_rev, const char *boot_id,
    probe_context_t *probe, const ethernet_candidate_t *ethernet)
{
    bool hello = !s->hello;
    char request_id[33];
    esp_err_t random_error = candidate ? random_id_raw(request_id) : random_id(request_id);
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
        esp_err_t e = telemetry_snapshot(snapshot, sizeof snapshot, ethernet ? NETWORK_ETHERNET : candidate ? NETWORK_WIFI : network_manager_transport());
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
    const char *operation = hello ? "session/bootstrap" : "session/ready";
    esp_err_t e = ESP_ERR_INVALID_SIZE;
    if (strlen(json) < 2048) e = probe ? probe_post(probe, operation, json, response, sizeof response) :
        erp_gateway_device_post_via(operation, json, response, sizeof response,
            ethernet ? https_post_ethernet : candidate ? https_post_wifi : network_manager_post);
    free(json);
    cJSON *ack = e == ESP_OK ? parse(response) : NULL;
    const cJSON *v = member(ack, "version"), *g = member(ack, "generation"), *lease = member(ack, "leaseMs");
    const char *sid = cJSON_GetStringValue(member(ack, "sessionId"));
    bool good = cJSON_IsNumber(v) && v->valuedouble == 1 && cJSON_IsNumber(g) && g->valuedouble == s->epoch &&
        equals(ack, "type", hello ? "SERVER_HELLO_ACK" : "SERVER_REPORT_ACK") && equals(ack, "deviceId", device_id) &&
        equals(ack, "bootId", boot_id) && equals(ack, "requestId", request_id) && equals(ack, "sessionNonce", s->nonce) &&
        identifier(sid, sizeof s->id) && (probe ? probe_current(probe) : ethernet ? ethernet_candidate_current(ethernet) : network_manager_is_current(s->epoch));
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
static esp_err_t exchange(session_t *s, bool online, bool qualified, bool busy, bool candidate)
{
    return exchange_with(s, online, qualified, busy, candidate, device_id, model, hw_rev, boot_id, NULL, NULL);
}
/* Deliberately validate only these three fields, never fake WiFi credentials to
 * pass ConfigStore's whole-candidate validator. Strict DNS authority, no URL path,
 * port, literal IP, credentials, redirect target or enrollment token exchange. */
static bool probe_input(const char *origin, const char *site, const char *key)
{
    if (!origin || !site || !key || strlen(origin) > 127 || strncmp(origin, "https://", 8) ||
        !*site || strlen(site) > 32 || strlen(key) < 32 || strlen(key) > 192) return false;
    for (const char *p = site; *p; ++p) if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
        (*p >= '0' && *p <= '9') || *p == '-')) return false;
    for (const unsigned char *p = (const unsigned char *)key; *p; ++p) if (*p < 0x21 || *p > 0x7e) return false;
    const char *host = origin + 8, *label = host;
    bool nonnumeric = false;
    if (!*host) return false;
    for (const char *p = host;; ++p) {
        if (*p == '.' || !*p) {
            size_t n = (size_t)(p - label);
            if (!n || n > 63 || *label == '-' || p[-1] == '-') return false;
            if (!*p) break;
            label = p + 1;
        } else {
            if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-')) return false;
            if (*p < '0' || *p > '9') nonnumeric = true;
        }
    }
    return nonnumeric;
}
esp_err_t server_session_provision_probe(const char *origin, const char *site,
    const char *access_key, uint32_t wifi_epoch, server_provision_result_t *r)
{
    if (!r) return ESP_ERR_INVALID_ARG;
    memset(r, 0, sizeof *r);
    esp_err_t e = ESP_ERR_INVALID_ARG;
    r->layer = PROVISION_ERROR_INPUT;
    if (!probe_input(origin, site, access_key)) goto done;
    config_setup_snapshot_t snapshot;
    e = config_store_setup_snapshot(&snapshot);
    bool identity_ok = e == ESP_OK && snapshot.identity_ready && snapshot.protocol == 1;
    /* Drop old credentials immediately; only read-only identity is needed. */
    memset(&snapshot.values, 0, sizeof snapshot.values);
    if (!identity_ok) { r->layer = PROVISION_ERROR_IDENTITY_MISSING; if (e == ESP_OK) e = ESP_ERR_INVALID_STATE; goto done; }
    probe_context_t p = {.origin=origin, .wifi_epoch=wifi_epoch, .result=r};
    if (!probe_current(&p)) { r->layer = PROVISION_ERROR_WIFI_EPOCH; e = ESP_ERR_INVALID_STATE; goto done; }
    if (time(NULL) < 1735689600) {
        r->tls = PROVISION_CHECK_FAIL; r->layer = PROVISION_ERROR_TIME_UNAVAILABLE;
        e = ESP_ERR_INVALID_STATE; goto done;
    }
    r->dns = PROVISION_CHECK_PENDING;
    e = https_dns_probe(origin + 8, 5000);
    r->dns = e == ESP_OK ? PROVISION_CHECK_PASS : PROVISION_CHECK_FAIL;
    if (e != ESP_OK) { r->layer = PROVISION_ERROR_DNS; goto done; }
    if (!probe_current(&p)) { r->layer = PROVISION_ERROR_WIFI_EPOCH; e = ESP_ERR_INVALID_STATE; goto done; }
    session_t candidate = {.epoch=wifi_epoch};
    char authorization[200];
    e = ensure_boot_id();
    if (e == ESP_OK) e = random_id_raw(candidate.nonce);
    if (e != ESP_OK) { r->layer = PROVISION_ERROR_RANDOM; goto done; }
    snprintf(authorization, sizeof authorization, "Bearer %s", access_key);
    p.authorization = authorization;
    r->auth = PROVISION_CHECK_PENDING; r->bootstrap = PROVISION_CHECK_PENDING;
    r->layer = PROVISION_ERROR_NONE;
    e = exchange_with(&candidate, false, false, false, true, snapshot.device_id, snapshot.model, snapshot.hw_rev, boot_id, &p, NULL);
    r->bootstrap = e == ESP_OK ? PROVISION_CHECK_PASS : PROVISION_CHECK_FAIL;
    if (e == ESP_OK) {
        r->auth = PROVISION_CHECK_PASS; r->ready = PROVISION_CHECK_PENDING;
        e = exchange_with(&candidate, false, false, false, true, snapshot.device_id, snapshot.model, snapshot.hw_rev, boot_id, &p, NULL);
        if (e == ESP_OK && (!candidate.ready || !probe_current(&p))) { e = ESP_ERR_INVALID_STATE; r->layer = PROVISION_ERROR_WIFI_EPOCH; }
        r->ready = e == ESP_OK ? PROVISION_CHECK_PASS : PROVISION_CHECK_FAIL;
        if (e != ESP_OK && r->layer == PROVISION_ERROR_NONE) r->layer = PROVISION_ERROR_READY;
    } else if (r->layer == PROVISION_ERROR_NONE) r->layer = PROVISION_ERROR_BOOTSTRAP;
    /* An unproven credential is not success, including HTTP200 malformed ACK. */
    if (r->auth == PROVISION_CHECK_PENDING) r->auth = PROVISION_CHECK_FAIL;
    memset(authorization, 0, sizeof authorization);
    memset(&candidate, 0, sizeof candidate);
 done:
    r->error = e;
    return e;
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
#if CONFIG_CAB_ETHERNET_W5500
    if (network_manager_ethernet_recovery_due()) {
        ethernet_candidate_t p = {.base_generation=network_manager_generation(), .link_epoch=ethernet_link_session()};
        session_t candidate = {.epoch=p.base_generation == UINT32_MAX ? 0 : p.base_generation + 1};
        /* Raw RNG errors belong to this candidate, never to the active lease. */
        esp_err_t e = candidate.epoch ? ensure_boot_id() : ESP_ERR_INVALID_STATE;
        if (e == ESP_OK) e = random_id_raw(candidate.nonce);
        if (e == ESP_OK) e = exchange_with(&candidate, online, qualified, busy, true,
            device_id, model, hw_rev, boot_id, NULL, &p);
        if (e == ESP_OK) e = exchange_with(&candidate, online, qualified, busy, true,
            device_id, model, hw_rev, boot_id, NULL, &p);
        network_ethernet_promotion_t promotion;
        if (e == ESP_OK && candidate.ready && ethernet_candidate_current(&p) &&
            network_manager_confirm_ethernet_recovery(p.base_generation, p.link_epoch, &promotion)) {
            /* Authorize only if the promoted lease is still current. The worker
             * owns both this publication and the following active assignment. */
            if (!network_manager_server_result(candidate.epoch, true)) {
                network_manager_reject_ethernet_recovery(promotion);
                active.ready = false;
                return ESP_ERR_INVALID_STATE;
            }
            active = candidate;
            const char event[] = "{\"phase\":\"ethernet_report_ack\",\"serverOnline\":true}";
            esp_err_t staged = event_journal_submit(RUNTIME_EVENT_SESSION, event, sizeof event - 1, esp_timer_get_time()/1000);
            if (staged != ESP_OK) ESP_LOGW("session", "event staging failed: %d", staged);
        } else network_manager_defer_ethernet_recovery();
    }
#endif
    if (network_manager_wifi_recovery_due()) {
        session_t candidate = {.epoch=active.epoch};
        uint32_t candidate_wifi_epoch = wifi_link_session();
        /* Candidate-only RNG failures must not revoke the live cellular lease. */
        esp_err_t e = ensure_boot_id();
        if (e == ESP_OK) e = random_id_raw(candidate.nonce);
        if (e == ESP_OK && candidate_wifi_epoch && candidate_wifi_epoch == wifi_link_session() && network_manager_is_current(candidate.epoch))
            e = exchange(&candidate, online, qualified, busy, true);
        if (e == ESP_OK && candidate_wifi_epoch && candidate_wifi_epoch == wifi_link_session() && network_manager_is_current(candidate.epoch))
            e = exchange(&candidate, online, qualified, busy, true);
        if (e == ESP_OK && candidate.ready &&
            network_manager_confirm_wifi_recovery(candidate.epoch, candidate_wifi_epoch)) {
            /* Both WiFi ACKs succeeded while active cellular was untouched. Cut
             * over now, invalidate old commands, and establish a fresh epoch. */
            e = reset(&active, network_manager_generation());
            if (e != ESP_OK) return e;
        } else network_manager_defer_wifi_recovery();
    }
    unsigned adh_bits = (online ? 1u : 0u) | (qualified ? 2u : 0u) | (busy ? 4u : 0u);
    if (active.ready && active.reported_adh == adh_bits && esp_timer_get_time() < active.report_at && server_session_ready()) return ESP_OK;
    if (!network_manager_handshaking(active.epoch)) {
        active.ready = false;
        return ESP_ERR_INVALID_STATE;
    }
    bool was_ready = active.ready, was_hello = active.hello;
    esp_err_t e = exchange(&active, online, qualified, busy, false);
    if (e != ESP_OK) { active.ready = false; network_manager_server_result(active.epoch, false); return e; }
    if (active.ready && !network_manager_server_result(active.epoch, true)) {
        active.ready = false;
        return ESP_ERR_INVALID_STATE;
    }
    if ((!was_ready && active.ready) || (!was_hello && active.hello)) {
        const char *event = active.ready ? "{\"phase\":\"report_ack\",\"serverOnline\":true}" : "{\"phase\":\"hello_ack\"}";
        esp_err_t event_error = event_journal_submit(RUNTIME_EVENT_SESSION, event, strlen(event), esp_timer_get_time()/1000);
        if (event_error != ESP_OK) ESP_LOGW("session", "event staging failed: %d", event_error);
    }
    return ESP_OK;
}
