#include "ota_service.h"
#include "ota_release_policy.h"
#include "adh_local.h"
#include "erp_https.h"
#include "server_session.h"
#include "network_manager.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "cJSON.h"
#include "event_journal.h"
#include "runtime_events.h"
#include <stdio.h>
#include <string.h>

#define OTA_RESPONSE_MAX 3072
#define OTA_RETRY_US (300LL * 1000000)
#define OTA_METERED_POLL_US (3600LL * 1000000)
static int64_t s_next_poll;
static bool s_no_update;
/* Trusted release policy is build input, never manifest/configuration data. */
static const ota_policy_t policy = {
    .target = OTA_RELEASE_TARGET, .model = OTA_RELEASE_MODEL,
    .running_release = OTA_RELEASE_COUNTER, .max_image_size = 0x200000,
    .public_key_pem = OTA_RELEASE_PUBLIC_KEY_PEM
};
static ota_service_status_t s_status = {.phase = "idle", .last_result = ESP_OK};
static bool service_enabled(void)
{ return policy.target[0] && policy.public_key_pem[0] && policy.running_release; }
void ota_service_status(ota_service_status_t *out)
{
    if (!out) return;
    *out = s_status;
    out->enabled = service_enabled();
    out->running_release = policy.running_release;
    if (!out->enabled) { out->phase = "disabled"; out->last_result = ESP_ERR_NOT_SUPPORTED; }
}
static esp_err_t service_result(const char *phase, esp_err_t result)
{
    s_status.phase = phase; s_status.last_result = result; return result;
}
static void ota_event(const char *phase, uint32_t counter, esp_err_t result, bool durable)
{
    char payload[192];
    int n = snprintf(payload, sizeof payload,
        "{\"phase\":\"%s\",\"release_counter\":%lu,\"result\":%d,\"boot_health_confirmed\":false}",
        phase, (unsigned long)counter, (int)result);
    if (n <= 0 || (size_t)n >= sizeof payload) return;
    uint64_t uptime_ms = (uint64_t)(esp_timer_get_time() / 1000);
    /* Best effort only: staged is not durable; full/failed journal must never
     * cause repeated install or falsely mark the new boot healthy. */
    if (durable)
        (void)event_journal_append(RUNTIME_EVENT_OTA, payload, (size_t)n, uptime_ms, NULL);
    else
        (void)event_journal_submit(RUNTIME_EVENT_OTA, payload, (size_t)n, uptime_ms);
}
/* Bound parser recursion before cJSON allocates/recurses, and reject decoded
 * NULs so C-string comparisons cannot ignore hidden suffixes. */
static bool bounded_json(const char *s, size_t size)
{
    unsigned depth = 0; bool quoted = false;
    for (size_t i = 0; i < size; ++i) {
        char c = s[i];
        if (!c) return i == size - 1 && !quoted && depth == 0;
        if (quoted) {
            if (c == '\\') {
                if (++i >= size) return false;
                if (s[i] == 'u' && i + 4 < size && !memcmp(s + i + 1, "0000", 4))
                    return false;
            } else if (c == '"') quoted = false;
        } else if (c == '"') quoted = true;
        else if (c == '{' || c == '[') { if (++depth > 8) return false; }
        else if (c == '}' || c == ']') { if (!depth) return false; --depth; }
    }
    return !quoted && depth == 0;
}
static bool unique_object(const cJSON *o)
{
    if (!cJSON_IsObject(o)) return false;
    for (const cJSON *a = o->child; a; a = a->next) {
        if (!a->string) return false;
        for (const cJSON *b = a->next; b; b = b->next)
            if (b->string && !strcmp(a->string, b->string)) return false;
    }
    return true;
}
static bool get_u32(const cJSON *o, const char *key, uint32_t *value)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v) || v->valuedouble < 0 || v->valuedouble > UINT32_MAX)
        return false;
    uint32_t n = (uint32_t)v->valuedouble;
    if ((double)n != v->valuedouble) return false;
    *value = n; return true;
}
static bool get_text(const cJSON *o, const char *key, char *out, size_t capacity)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsString(v) || !v->valuestring || !v->valuestring[0] ||
        strlen(v->valuestring) >= capacity) return false;
    strcpy(out, v->valuestring); return true;
}
static int nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1; /* canonical lowercase hex */
}
static bool get_hex(const cJSON *o, const char *key, uint8_t *out, size_t size)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsString(v) || !v->valuestring || strlen(v->valuestring) != size * 2)
        return false;
    for (size_t i = 0; i < size; ++i) {
        int a = nibble(v->valuestring[i * 2]), b = nibble(v->valuestring[i * 2 + 1]);
        if (a < 0 || b < 0) return false;
        out[i] = (uint8_t)((a << 4) | b);
    }
    return true;
}
esp_err_t ota_service_parse_manifest(const char *json, size_t size,
                                     bool *available, ota_manifest_t *out)
{
    if (!json || !size || size > OTA_RESPONSE_MAX || !available || !out)
        return ESP_ERR_INVALID_ARG;
    *available = false; memset(out, 0, sizeof *out);
    if (!bounded_json(json, size)) return ESP_ERR_INVALID_ARG;
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(json, size, &end, false);
    if (!root) return ESP_ERR_INVALID_ARG;
    while (end && end < json + size && (*end == ' ' || *end == '\r' || *end == '\n' || *end == '\t')) ++end;
    /* size can include exactly one terminal NUL, never hidden trailing data. */
    bool trailing_ok = end == json + size ||
                       (end == json + size - 1 && *end == '\0');
    uint32_t schema = 0;
    const cJSON *av = cJSON_GetObjectItemCaseSensitive(root, "available");
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (!trailing_ok || !unique_object(root) || !get_u32(root, "schema", &schema) ||
        schema != 1 || !cJSON_IsBool(av)) goto done;
    if (cJSON_IsFalse(av)) { err = ESP_OK; goto done; }
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(root, "manifest");
    if (!unique_object(m)) goto done;
    ota_manifest_t parsed = {0};
    uint32_t kind = 0;
    if (!get_u32(m, "kind", &kind) || kind != OTA_IMAGE_ESP32 ||
        !get_u32(m, "release_counter", &parsed.release_counter) ||
        !get_u32(m, "image_size", &parsed.image_size) ||
        !get_u32(m, "model", &parsed.model) ||
        !get_text(m, "target", parsed.target, sizeof parsed.target) ||
        !get_text(m, "version", parsed.version, sizeof parsed.version) ||
        !get_text(m, "url", parsed.url, sizeof parsed.url) ||
        !get_hex(m, "sha256", parsed.sha256, sizeof parsed.sha256)) goto done;
    const cJSON *sig = cJSON_GetObjectItemCaseSensitive(m, "signature");
    if (!cJSON_IsString(sig) || !sig->valuestring) goto done;
    parsed.signature_size = strlen(sig->valuestring) / 2;
    if (parsed.signature_size < 256 || parsed.signature_size > OTA_SIGNATURE_MAX ||
        !get_hex(m, "signature", parsed.signature, parsed.signature_size)) goto done;
    parsed.kind = (ota_image_kind_t)kind;
    uint8_t canonical[OTA_MANIFEST_WIRE_SIZE];
    err = ota_manifest_encode(&parsed, canonical);
    if (err == ESP_OK) { *out = parsed; *available = true; }
done:
    cJSON_Delete(root); return err;
}
/* Keep the manifest session generation bound through boot commit, not only
 * the network generation captured later by the stream factory. */
typedef struct { ota_transport_t base; void *stream; uint32_t generation; } bound_stream_t;
static esp_err_t bound_open(void *ctx, const char *url, void **stream)
{
    bound_stream_t *b = ctx;
    if (!server_session_command_allowed(b->generation)) return ESP_ERR_INVALID_STATE;
    esp_err_t err = b->base.open(b->base.ctx, url, &b->stream);
    if (err != ESP_OK) return err;
    *stream = b; return ESP_OK;
}
static int bound_read(void *stream, void *buffer, size_t size)
{
    bound_stream_t *b = stream;
    return b->base.read(b->stream, buffer, size);
}
static bool bound_valid(void *stream)
{
    bound_stream_t *b = stream;
    /* The synchronous download cannot renew a short command lease. Open was
     * authorized above; retain its immutable network generation and the base
     * stream's existing bounded lifetime, not physical-command permission. */
    return network_manager_is_current(b->generation) && b->base.valid(b->stream);
}
static void bound_close(void *stream)
{
    bound_stream_t *b = stream; b->base.close(b->stream);
}
static esp_err_t acquire_maintenance(void *unused)
{ (void)unused; return adh_local_maintenance_acquire(); }
static void release_maintenance(void *unused)
{ (void)unused; adh_local_maintenance_release(); }
esp_err_t ota_service_tick(void)
{
    if (!service_enabled()) return service_result("disabled", ESP_ERR_NOT_SUPPORTED);
    if (server_session_legacy_mode() || !server_session_ready())
        return service_result("waiting_session", ESP_ERR_INVALID_STATE);
    int64_t now = esp_timer_get_time();
    /* Re-evaluate the delay on the current uplink so a cellular check does
     * not suppress wired updates for an hour after a route change. */
    int64_t next_poll = s_next_poll;
    if (s_no_update && network_manager_transport() != NETWORK_ETHERNET)
        next_poll += OTA_METERED_POLL_US - OTA_RETRY_US;
    if (now < next_poll) return ESP_OK;
    s_no_update = false;
    s_next_poll = now + OTA_RETRY_US;
    uint32_t generation = server_session_generation();
    if (!server_session_command_allowed(generation)) return service_result("waiting_session", ESP_ERR_INVALID_STATE);
    cJSON *request = cJSON_CreateObject();
    if (!request) return service_result("query_failed", ESP_ERR_NO_MEM);
    bool built = cJSON_AddNumberToObject(request, "schema", 1) &&
                 cJSON_AddStringToObject(request, "session_id", server_session_id()) &&
                 cJSON_AddStringToObject(request, "target", policy.target) &&
                 cJSON_AddNumberToObject(request, "release_counter", policy.running_release) &&
                 cJSON_AddStringToObject(request, "version", esp_app_get_description()->version);
    char *body = built ? cJSON_PrintUnformatted(request) : NULL;
    cJSON_Delete(request);
    if (!body) return service_result("query_failed", ESP_ERR_NO_MEM);
    char response[OTA_RESPONSE_MAX] = {0};
    s_status.last_check_ms = (uint64_t)(esp_timer_get_time() / 1000);
    (void)service_result("querying", ESP_OK);
    esp_err_t err = server_session_post("firmware/manifest", body, response, sizeof response);
    cJSON_free(body);
    if (err != ESP_OK) return service_result("query_failed", err);
    if (!server_session_command_allowed(generation)) return service_result("query_failed", ESP_ERR_INVALID_STATE);
    ota_manifest_t manifest;
    bool available;
    err = ota_service_parse_manifest(response, strlen(response), &available, &manifest);
    if (err != ESP_OK) { ota_event("manifest_decode_failed", 0, err, false); return service_result("manifest_rejected", err); }
    if (!available) { s_no_update = true; return service_result("no_update", ESP_OK); }
    (void)service_result("installing", ESP_OK);
    /* An installer attempt, not a claim that manifest verification passed. */
    ota_event("install_started", manifest.release_counter, ESP_OK, false);
    bound_stream_t bound = {.base = https_ota_transport(), .generation = generation};
    if (!bound.base.open || !bound.base.read || !bound.base.valid || !bound.base.close) {
        ota_event("install_failed", manifest.release_counter, ESP_ERR_NOT_SUPPORTED, false);
        return service_result("install_failed", ESP_ERR_NOT_SUPPORTED);
    }
    ota_transport_t transport = {.ctx = &bound, .open = bound_open, .read = bound_read,
                                 .valid = bound_valid, .close = bound_close};
    const ota_maintenance_t maintenance = {.acquire = acquire_maintenance, .release = release_maintenance};
    bool manifest_rejected;
    err = ota_manager_install(&manifest, &policy, &transport, &maintenance, &manifest_rejected);
    if (err == ESP_OK) {
        /* Synchronous attempt from the NON-control network worker, before
         * restart. This means installed/boot-committed, NEVER boot healthy. */
        (void)service_result("boot_committed", ESP_OK);
        ota_event("boot_partition_committed", manifest.release_counter, ESP_OK, true);
        esp_restart();
    } else {
        const char *phase = manifest_rejected ? "manifest_rejected" : "install_failed";
        (void)service_result(phase, err);
        ota_event(phase, manifest.release_counter, err, false);
    }
    return err;
}
