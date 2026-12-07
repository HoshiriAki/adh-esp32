#include "ota_service.h"
#include "ota_release_policy.h"
#include "adh_local.h"
#include "erp_https.h"
#include "network_manager.h"
#include "esp_app_desc.h"
#if defined(OTA_LEGACY_HOST_FIXTURE) && (defined(ESP_PLATFORM) || CONFIG_CAB_R1_WSS)
#error "Legacy OTA manifest polling is a host-only fixture"
#endif
#if CONFIG_CAB_R1_WSS
#include "nvs.h"
#elif defined(OTA_LEGACY_HOST_FIXTURE)
#include "erp_gateway.h"
#include "server_session.h"
#include "esp_system.h"
#endif
#include "esp_timer.h"
#include "cJSON.h"
#include "event_journal.h"
#include "runtime_events.h"
#include <stdio.h>
#include <string.h>

#define OTA_RESPONSE_MAX 3072
#ifdef OTA_LEGACY_HOST_FIXTURE
static int64_t s_next_poll;
#endif
/* Immutable compiled release identity plus the actual running native app label. */
static ota_policy_t service_policy(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    return (ota_policy_t){.target = OTA_RELEASE_TARGET, .model = OTA_RELEASE_MODEL,
                          .running_release = OTA_RELEASE_COUNTER,
                          .running_version = app ? app->version : NULL};
}
static ota_service_status_t s_status = {.phase = "idle", .last_result = ESP_OK};
#if CONFIG_CAB_R1_WSS || defined(OTA_LEGACY_HOST_FIXTURE)
static bool service_enabled(const ota_policy_t *policy)
{
    return policy->target[0] && policy->model && policy->running_release &&
           policy->running_version && policy->running_version[0] &&
           memchr(policy->running_version, '\0', OTA_VERSION_MAX);
}
#endif
void ota_service_status(ota_service_status_t *out)
{
    if (!out) return;
    *out = s_status;
    const ota_policy_t policy = service_policy();
#if CONFIG_CAB_R1_WSS || defined(OTA_LEGACY_HOST_FIXTURE)
    out->enabled = service_enabled(&policy);
#endif
    out->running_release = policy.running_release;
    if (!out->enabled) {
#if CONFIG_CAB_R1_WSS
        out->phase = "release_policy_unqualified";
#else
        out->phase = "disabled";
#endif
        out->last_result = ESP_ERR_NOT_SUPPORTED;
    }
}
#if CONFIG_CAB_R1_WSS || defined(OTA_LEGACY_HOST_FIXTURE)
static esp_err_t service_result(const char *phase, esp_err_t result)
{
    s_status.phase = phase; s_status.last_result = result; return result;
}
static esp_err_t ota_event_record(const char *phase, uint32_t counter, esp_err_t result,
                                  bool durable, bool healthy)
{
    char payload[192];
    int n = snprintf(payload, sizeof payload,
        "{\"phase\":\"%s\",\"release_counter\":%lu,\"result\":%d,\"boot_health_confirmed\":%s}",
        phase, (unsigned long)counter, (int)result, healthy ? "true" : "false");
    if (n <= 0 || (size_t)n >= sizeof payload) return ESP_ERR_INVALID_SIZE;
    uint64_t uptime_ms = (uint64_t)(esp_timer_get_time() / 1000);
    return durable ? event_journal_append(RUNTIME_EVENT_OTA, payload, (size_t)n, uptime_ms, NULL)
                   : event_journal_submit(RUNTIME_EVENT_OTA, payload, (size_t)n, uptime_ms);
}
#ifdef OTA_LEGACY_HOST_FIXTURE
static void ota_event(const char *phase, uint32_t counter, esp_err_t result, bool durable)
{
    /* Preserve legacy best-effort semantics for the fixture/legacy profile. */
    (void)ota_event_record(phase, counter, result, durable, false);
}
#endif
#endif
static bool json_space(char c)
{ return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static bool json_digit(char c)
{ return c >= '0' && c <= '9'; }

/* cJSON uses strtod; require JSON number grammar before the type/range check. */
static bool json_number(const char *s, size_t size, size_t *index)
{
    size_t i = *index;
    if (s[i] == '-') ++i;
    if (i == size || !json_digit(s[i])) return false;
    if (s[i] == '0') ++i;
    else do { ++i; } while (i < size && json_digit(s[i]));
    if (i < size && s[i] == '.') {
        if (++i == size || !json_digit(s[i])) return false;
        do { ++i; } while (i < size && json_digit(s[i]));
    }
    if (i < size && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < size && (s[i] == '+' || s[i] == '-')) ++i;
        if (i == size || !json_digit(s[i])) return false;
        do { ++i; } while (i < size && json_digit(s[i]));
    }
    if (i < size && s[i] && !json_space(s[i]) && s[i] != ',' && s[i] != '}' && s[i] != ']')
        return false;
    *index = i - 1;
    return true;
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
            if ((unsigned char)c < 0x20) return false;
            if (c == '\\') {
                if (++i >= size || !s[i]) return false;
                if (s[i] == 'u') {
                    if (i + 4 >= size || !memcmp(s + i + 1, "0000", 4)) return false;
                    for (unsigned j = 0; j < 4; ++j) {
                        char h = s[++i];
                        if (!json_digit(h) && (h < 'a' || h > 'f') && (h < 'A' || h > 'F'))
                            return false;
                    }
                } else if (!strchr("\"\\/bfnrt", s[i])) return false;
            } else if (c == '"') quoted = false;
        } else if ((unsigned char)c < 0x20 && !json_space(c)) return false;
        else if (c == '"') quoted = true;
        else if (c == '{' || c == '[') { if (++depth > 8) return false; }
        else if (c == '}' || c == ']') { if (!depth) return false; --depth; }
        else if ((json_digit(c) || c == '-') && !json_number(s, size, &i)) return false;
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
    if (!cJSON_IsNumber(v) || !(v->valuedouble >= 1 && v->valuedouble <= UINT32_MAX))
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
    while (end && end < json + size && json_space(*end)) ++end;
    /* size can include exactly one terminal NUL, never hidden trailing data. */
    bool trailing_ok = end == json + size ||
                       (end == json + size - 1 && *end == '\0');
    uint32_t schema = 0;
    const cJSON *av = cJSON_GetObjectItemCaseSensitive(root, "available");
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (!trailing_ok || !unique_object(root) || !get_u32(root, "schema", &schema) ||
        schema != 1 || !cJSON_IsBool(av)) goto done;
    if (cJSON_IsFalse(av)) {
        if (cJSON_GetArraySize(root) == 2) err = ESP_OK;
        goto done;
    }
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(root, "manifest");
    if (cJSON_GetArraySize(root) != 3 || !unique_object(m) || cJSON_GetArraySize(m) != 8) goto done;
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
    parsed.kind = (ota_image_kind_t)kind;
    err = ota_manifest_check_fields(&parsed);
    if (err == ESP_OK) { *out = parsed; *available = true; }
done:
    cJSON_Delete(root); return err;
}
#ifdef OTA_LEGACY_HOST_FIXTURE
/* Legacy fixture only. Keep the manifest session generation bound through
 * boot commit, not only the generation captured later by the stream factory. */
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
    const ota_policy_t policy = service_policy();
    if (!service_enabled(&policy)) return service_result("disabled", ESP_ERR_NOT_SUPPORTED);
    if (server_session_legacy_mode() || !server_session_ready())
        return service_result("waiting_session", ESP_ERR_INVALID_STATE);
    int64_t now = esp_timer_get_time();
    if (now < s_next_poll) return ESP_OK;
    s_next_poll = now + 300LL * 1000000;
    uint32_t generation = server_session_generation();
    if (!server_session_command_allowed(generation)) return service_result("waiting_session", ESP_ERR_INVALID_STATE);
    cJSON *request = cJSON_CreateObject();
    if (!request) return service_result("query_failed", ESP_ERR_NO_MEM);
    bool built = cJSON_AddNumberToObject(request, "schema", 1) &&
                 cJSON_AddStringToObject(request, "session_id", server_session_id()) &&
                 cJSON_AddStringToObject(request, "target", policy.target) &&
                 cJSON_AddNumberToObject(request, "release_counter", policy.running_release) &&
                 cJSON_AddStringToObject(request, "version", policy.running_version);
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
    if (!available) { s_next_poll = now + 3600LL * 1000000; return service_result("no_update", ESP_OK); }
    if (!https_ota_origin_matches(erp_gateway_origin(), manifest.url)) {
        ota_event("manifest_rejected", manifest.release_counter, ESP_ERR_INVALID_ARG, false);
        return service_result("manifest_rejected", ESP_ERR_INVALID_ARG);
    }
    (void)service_result("installing", ESP_OK);
    /* An installer attempt, not a claim that manifest validation passed. */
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
#elif CONFIG_CAB_R1_WSS
/* Single handoff record separate from the general journal namespace, in the
 * existing event_log partition. Never touches the application/config NVS.
 * Persist the exact image identity before changing native boot selection. */
#define OTA_ATTEMPT_SCHEMA 1u
#define OTA_ATTEMPT_INTEGRITY_CHECKED 1u
#define OTA_ATTEMPT_COMMITTED 2u
typedef struct {
    uint32_t schema, stage, counter;
    ota_boot_image_t image;
    char version[OTA_VERSION_MAX];
} ota_attempt_t;
static const char ota_partition[] = "event_log";
static const char ota_namespace[] = "ota_status";
static const char ota_key[] = "attempt_v1";
static ota_attempt_t s_committed;
static bool s_commit_saved;
static bool s_commit_reported;

static esp_err_t attempt_load(ota_attempt_t *attempt)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open_from_partition(ota_partition, ota_namespace, NVS_READONLY, &handle);
    if (err != ESP_OK) return err;
    size_t size = sizeof *attempt;
    err = nvs_get_blob(handle, ota_key, attempt, &size);
    nvs_close(handle);
    if (err != ESP_OK) return err;
    if (size != sizeof *attempt || attempt->schema != OTA_ATTEMPT_SCHEMA || !attempt->counter ||
        (attempt->stage != OTA_ATTEMPT_INTEGRITY_CHECKED && attempt->stage != OTA_ATTEMPT_COMMITTED) ||
        !attempt->version[0] || !memchr(attempt->version, 0, sizeof attempt->version))
        return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

static esp_err_t attempt_store(const ota_attempt_t *attempt)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open_from_partition(ota_partition, ota_namespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = attempt ? nvs_set_blob(handle, ota_key, attempt, sizeof *attempt)
                  : nvs_erase_key(handle, ota_key);
    if (!attempt && err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

static void capture_release(uint32_t counter, const char version[OTA_VERSION_MAX])
{
    s_status.counter = counter;
    if (version) {
        memcpy(s_status.version, version, sizeof s_status.version);
        s_status.version[sizeof s_status.version - 1] = 0;
    } else {
        memset(s_status.version, 0, sizeof s_status.version);
    }
}

static esp_err_t report(const char *phase, esp_err_t result, bool healthy)
{
    (void)service_result(phase, result);
    return ota_event_record(phase, s_status.counter, result, true, healthy);
}

static esp_err_t finish_boot(const ota_attempt_t *attempt, const char *phase, esp_err_t result, bool healthy)
{
    esp_err_t err = report(phase, result, healthy);
    /* Keep a marker on journal failure. A reset between durable append and
     * retiring it can report the same release phase again, never another install. */
    if (err == ESP_OK && attempt) err = attempt_store(NULL);
    return err;
}

esp_err_t ota_service_report_boot(void)
{
    if (s_committed.counter) return ESP_ERR_INVALID_STATE; /* never reconcile an unbooted commit */
    ota_attempt_t attempt;
    esp_err_t err = attempt_load(&attempt);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        bool pending;
        err = ota_manager_pending(&pending);
        if (err != ESP_OK || !pending) return err;
        const esp_app_desc_t *app = esp_app_get_description();
        capture_release(OTA_RELEASE_COUNTER, app ? app->version : NULL);
        return report("pending_verify", ESP_OK, false);
    }
    if (err != ESP_OK) return err;
    capture_release(attempt.counter, attempt.version);
    ota_boot_image_state_t state;
    err = ota_manager_observe_boot(&attempt.image, &state);
    if (err != ESP_OK) return report("failed", err, false); /* retain uncertain metadata */
    switch (state) {
    case OTA_BOOT_PENDING_VERIFY:
        /* Native running state proves boot selection even if reset interrupted
         * the call between native commit and its post-commit journal append. */
        if (attempt.stage == OTA_ATTEMPT_INTEGRITY_CHECKED) {
            attempt.stage = OTA_ATTEMPT_COMMITTED;
            (void)attempt_store(&attempt);
            (void)report("boot_committed", ESP_OK, false);
        }
        return report("pending_verify", ESP_OK, false);
    case OTA_BOOT_VALID:
        if (attempt.counter == OTA_RELEASE_COUNTER)
            return finish_boot(&attempt, "healthy", ESP_OK, true);
        return report("failed", ESP_ERR_INVALID_VERSION, false);
    case OTA_BOOT_ROLLED_BACK:
        if (attempt.stage == OTA_ATTEMPT_COMMITTED)
            return finish_boot(&attempt, "rolled_back", ESP_ERR_INVALID_STATE, false);
        /* A precommit interruption may leave old INVALID metadata in this slot. */
        return finish_boot(&attempt, "failed", ESP_ERR_INVALID_STATE, false);
    case OTA_BOOT_NOT_SELECTED:
        return finish_boot(&attempt, "failed", ESP_ERR_INVALID_STATE, false);
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t ota_service_confirm_boot_health(bool healthy)
{
    bool pending = false;
    esp_err_t err = ota_manager_pending(&pending);
    if (err != ESP_OK) return err;
    if (!pending) return ESP_ERR_INVALID_STATE;
    ota_attempt_t attempt;
    esp_err_t loaded = attempt_load(&attempt);
    const ota_attempt_t *tracked = loaded == ESP_OK ? &attempt : NULL;
    if (tracked) capture_release(attempt.counter, attempt.version);
    else {
        const esp_app_desc_t *app = esp_app_get_description();
        capture_release(OTA_RELEASE_COUNTER, app ? app->version : NULL);
    }
    if (healthy && tracked) {
        ota_boot_image_state_t state;
        err = ota_manager_observe_boot(&attempt.image, &state);
        if (err == ESP_OK && (state != OTA_BOOT_PENDING_VERIFY || attempt.counter != OTA_RELEASE_COUNTER))
            err = ESP_ERR_INVALID_VERSION;
    } else if (healthy && loaded != ESP_ERR_NVS_NOT_FOUND) {
        err = loaded;
    }
    if (!healthy || err != ESP_OK) {
        esp_err_t why = err == ESP_OK ? ESP_ERR_INVALID_STATE : err;
        (void)report("failed", why, false);
        esp_err_t rollback = ota_manager_confirm_health(false); /* generally reboots */
        return rollback == ESP_OK ? why : rollback;
    }
    err = ota_manager_confirm_health(true);
    if (err == ESP_OK && tracked) {
        ota_boot_image_state_t state;
        err = ota_manager_observe_boot(&attempt.image, &state);
        if (err == ESP_OK && state != OTA_BOOT_VALID) err = ESP_ERR_INVALID_STATE;
    }
    if (err != ESP_OK) {
        (void)report("failed", err, false);
        return err;
    }
    (void)finish_boot(tracked, "healthy", ESP_OK, true);
    return ESP_OK;
}

typedef struct {
    ota_attempt_t attempt;
    uint32_t generation;
    bool deferred;
    bool (*safe)(void *);
    void *ctx;
} ota_install_context_t;

static esp_err_t announced_acquire(void *opaque)
{
    ota_install_context_t *tx = opaque;
    esp_err_t err = adh_local_maintenance_acquire();
    if (err != ESP_OK) { tx->deferred = true; return err; }
    if (tx->safe(tx->ctx) && network_manager_is_current(tx->generation)) return ESP_OK;
    adh_local_maintenance_release();
    tx->deferred = true;
    return ESP_ERR_INVALID_STATE;
}

static void announced_release(void *opaque)
{ (void)opaque; adh_local_maintenance_release(); }

static esp_err_t announced_downloaded(void *opaque)
{ (void)opaque; return report("downloaded", ESP_OK, false); }

static esp_err_t announced_integrity_checked(void *opaque, const ota_boot_image_t *image)
{
    ota_install_context_t *tx = opaque;
    if (!tx->safe(tx->ctx)) { tx->deferred = true; return ESP_ERR_INVALID_STATE; }
    tx->attempt.image = *image;
    esp_err_t err = report("integrity_checked", ESP_OK, false);
    if (err == ESP_OK) err = attempt_store(&tx->attempt);
    if (err == ESP_OK && !tx->safe(tx->ctx)) { tx->deferred = true; return ESP_ERR_INVALID_STATE; }
    return err;
}

esp_err_t ota_service_persist_boot_commit(void)
{
    if (!s_committed.counter) return ESP_ERR_INVALID_STATE;
    if (s_commit_reported) return ESP_OK;
    esp_err_t err = ESP_OK;
    if (!s_commit_saved) {
        err = attempt_store(&s_committed);
        if (err != ESP_OK) return err;
        s_commit_saved = true;
    }
    err = report("boot_committed", ESP_OK, false);
    if (err == ESP_OK) s_commit_reported = true;
    return err;
}

esp_err_t ota_service_install_announced(const char *json, size_t len, const char *origin,
                                        const char *authorization, uint32_t generation,
                                        bool (*maintenance_safe)(void *), void *ctx)
{
    if (s_committed.counter) return ESP_ERR_INVALID_STATE; /* do not replace an already committed boot */
    capture_release(0, NULL);
    const ota_policy_t policy = service_policy();
    if (!service_enabled(&policy)) return service_result("release_policy_unqualified", ESP_ERR_NOT_SUPPORTED);
    if (!origin || !authorization || !*authorization || !generation || !maintenance_safe)
        return service_result("failed", ESP_ERR_INVALID_ARG);
    if (!network_manager_is_current(generation)) return service_result("failed", ESP_ERR_INVALID_STATE);
    s_status.last_check_ms = (uint64_t)(esp_timer_get_time() / 1000);
    ota_manifest_t manifest;
    bool available;
    esp_err_t err = ota_service_parse_manifest(json, len, &available, &manifest);
    if (err != ESP_OK || !available) {
        if (err == ESP_OK) err = ESP_ERR_INVALID_ARG;
        (void)report("failed", err, false);
        return err;
    }
    capture_release(manifest.release_counter, manifest.version);
    if (!https_ota_origin_matches(origin, manifest.url)) {
        (void)report("failed", ESP_ERR_INVALID_ARG, false);
        return ESP_ERR_INVALID_ARG;
    }
    ota_install_context_t tx = {.generation = generation, .safe = maintenance_safe, .ctx = ctx};
    err = attempt_load(&tx.attempt);
    if (err != ESP_ERR_NVS_NOT_FOUND) {
        if (err == ESP_OK) err = ESP_ERR_INVALID_STATE;
        (void)report("failed", err, false);
        return err;
    }
    event_journal_stats_t stats;
    err = event_journal_get_stats(&stats);
    if (err == ESP_OK) err = stats.storage_error;
    if (err != ESP_OK) return service_result("deferred", err);
    /* Initial headroom for announced/downloaded/integrity_checked/boot_committed. Other
     * producers can still race, so final boot persistence remains retryable. */
    if (stats.durable_count + stats.staged_count > EVENT_JOURNAL_CAPACITY - 4u)
        return service_result("deferred", ESP_ERR_NO_MEM);
    tx.attempt = (ota_attempt_t){.schema = OTA_ATTEMPT_SCHEMA, .stage = OTA_ATTEMPT_INTEGRITY_CHECKED,
                                 .counter = manifest.release_counter};
    memcpy(tx.attempt.version, manifest.version, sizeof tx.attempt.version);
    err = report("announced", ESP_OK, false);
    if (err == ESP_OK) {
        const https_ota_binding_t binding = {.origin = origin, .authorization = authorization,
                                              .generation = generation};
        ota_transport_t transport = https_ota_transport_announced(&binding);
        const ota_maintenance_t maintenance = {.ctx = &tx, .acquire = announced_acquire,
                                                .release = announced_release};
        const ota_install_observer_t observer = {.ctx = &tx, .downloaded = announced_downloaded,
                                                 .integrity_checked = announced_integrity_checked};
        err = ota_manager_install_observed(&manifest, &policy, &transport, &maintenance, &observer);
    }
    if (err != ESP_OK) {
        (void)report(tx.deferred ? "deferred" : "failed", err, false);
        return err;
    }
    tx.attempt.stage = OTA_ATTEMPT_COMMITTED;
    s_committed = tx.attempt;
    (void)service_result("boot_committed", ESP_OK);
    (void)ota_service_persist_boot_commit();
    return ESP_OK; /* worker explicitly reboots only after durable handoff */
}
#else
esp_err_t ota_service_tick(void) { return ESP_ERR_NOT_SUPPORTED; }
#endif
