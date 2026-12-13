#include "ota_manager.h"
#include "network_manager.h"
#include "adh_isp.h"
#include "ota_service.h"
#include "cJSON.h"
#include "event_journal.h"
#include "runtime_events.h"
#include "esp_ota_ops.h"
#include "ota_fixtures.h"
#include "mbedtls/pk.h"

/* Count real RSA verification, without replacing the cryptographic operation. */
static int rsa_verifications;
int __real_mbedtls_pk_verify(mbedtls_pk_context *, mbedtls_md_type_t,
                            const unsigned char *, size_t, const unsigned char *, size_t);
int __wrap_mbedtls_pk_verify(mbedtls_pk_context *key, mbedtls_md_type_t md,
                            const unsigned char *hash, size_t hash_size,
                            const unsigned char *signature, size_t signature_size)
{
    ++rsa_verifications;
    return __real_mbedtls_pk_verify(key, md, hash, hash_size, signature, signature_size);
}
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { FAIL_NONE, FAIL_OPEN, FAIL_BEGIN, FAIL_READ, FAIL_WRITE, FAIL_END,
       FAIL_DESC, FAIL_SET_BOOT, FAIL_STALE, FAIL_TRUNCATE, FAIL_OVERSIZE, FAIL_DIGEST };
static int failure, locked, locks, releases, opens, closes, writes, aborts, boots;
static int validations, rollbacks, pending_state, slot_missing, stale, busy;
static uint32_t flash_size;
static size_t pos;
static int download_progress_mode, lose_lease_in_acquire, generation_current = 1;
static void progress_download(void);
static esp_partition_t running = {0x120000, 0x200000, 16};
static esp_partition_t destination = {0x320000, 0x200000, 17};
static esp_app_desc_t app = {.project_name = "gateway", .version = "2.0"};
static void reset(void)
{
    failure = FAIL_NONE; locked = locks = releases = opens = closes = writes = aborts = boots = 0;
    validations = rollbacks = pending_state = slot_missing = stale = busy = 0;
    flash_size = 8 * 1024 * 1024; pos = 0; rsa_verifications = 0;
}
static esp_err_t acquire(void *ctx)
{
    (void)ctx;
    if (busy) return ESP_ERR_TIMEOUT;
    assert(!locked); locked = 1; ++locks; return ESP_OK;
}
static void release(void *ctx)
{
    (void)ctx; assert(locked); locked = 0; ++releases;
}
static esp_err_t stream_open(void *ctx, const char *url, void **out)
{
    (void)ctx; assert(locked); assert(!strncmp(url, "https://", 8)); ++opens;
    if (failure == FAIL_OPEN) return ESP_FAIL;
    *out = &pos; return ESP_OK;
}
static int stream_read(void *s, void *buffer, size_t capacity)
{
    assert(s == &pos); assert(locked);
    progress_download();
    if (failure == FAIL_READ) return -1;
    if (failure == FAIL_STALE) stale = 1;
    size_t total = sizeof test_image;
    if (failure == FAIL_TRUNCATE) --total;
    if (pos >= total) {
        if (failure == FAIL_OVERSIZE && pos == total) { ++pos; *(char *)buffer = 0; return 1; }
        return 0;
    }
    size_t n = total - pos;
    if (n > 91) n = 91;
    assert(n <= capacity); memcpy(buffer, test_image + pos, n); pos += n;
    if (failure == FAIL_DIGEST) ((unsigned char *)buffer)[0] ^= 1;
    return (int)n;
}
static bool stream_valid(void *s) { assert(s == &pos); return !stale; }
static void stream_close(void *s) { assert(s == &pos); assert(locked); ++closes; }
const esp_partition_t *esp_ota_get_running_partition(void) { return &running; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *p)
{ (void)p; return &destination; }
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{ (void)type; (void)label; return slot_missing ? NULL : subtype == 16 ? &running : &destination; }
esp_err_t esp_flash_get_size(void *chip, uint32_t *size)
{ (void)chip; *size = flash_size; return ESP_OK; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *s)
{ (void)p; *s = pending_state ? ESP_OTA_IMG_PENDING_VERIFY : ESP_OTA_IMG_VALID; return ESP_OK; }
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) { ++validations; return ESP_OK; }
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void) { ++rollbacks; return ESP_OK; }
esp_err_t esp_ota_begin(const esp_partition_t *p, size_t n, esp_ota_handle_t *h)
{ assert(p == &destination && n == OTA_WITH_SEQUENTIAL_WRITES && locked); *h = 1; return failure == FAIL_BEGIN ? ESP_FAIL : ESP_OK; }
esp_err_t esp_ota_write(esp_ota_handle_t h, const void *p, size_t n)
{ (void)p; assert(h == 1 && n && locked); ++writes; return failure == FAIL_WRITE ? ESP_FAIL : ESP_OK; }
esp_err_t esp_ota_end(esp_ota_handle_t h)
{ assert(h == 1 && locked); return failure == FAIL_END ? ESP_FAIL : ESP_OK; }
esp_err_t esp_ota_abort(esp_ota_handle_t h) { assert(h == 1 && locked); ++aborts; return ESP_OK; }
esp_err_t esp_ota_get_partition_description(const esp_partition_t *p, esp_app_desc_t *desc)
{ assert(p == &destination); *desc = app; return failure == FAIL_DESC ? ESP_FAIL : ESP_OK; }
const esp_app_desc_t *esp_app_get_description(void) { return &app; }
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{ assert(p == &destination && locked); ++boots; return failure == FAIL_SET_BOOT ? ESP_FAIL : ESP_OK; }

static ota_manifest_t manifest(ota_image_kind_t kind)
{
    ota_manifest_t m = {.kind = kind, .release_counter = 2, .image_size = sizeof test_image,
                        .model = 100, .signature_size = 256};
    strcpy(m.target, "board-rev-a"); strcpy(m.version, "2.0");
    strcpy(m.url, "https://updates.example/image.bin");
    /* Fixture canonical data was signed independently by Python cryptography. */
    const unsigned char *canonical = kind == OTA_IMAGE_ESP32 ? esp_canonical : adh_canonical;
    memcpy(m.sha256, canonical + OTA_MANIFEST_WIRE_SIZE - 32, 32);
    memcpy(m.signature, kind == OTA_IMAGE_ESP32 ? esp_signature : adh_signature, 256);
    return m;
}
static ota_policy_t policy(void)
{
    return (ota_policy_t){.target = "board-rev-a", .model = 100, .running_release = 1,
        .max_image_size = ADH_ISP_MAX_IMAGE, .public_key_pem = (const char *)test_public_key};
}
static const ota_transport_t transport = {.open = stream_open, .read = stream_read,
                                          .valid = stream_valid, .close = stream_close};
static const ota_maintenance_t maintenance = {.acquire = acquire, .release = release};
static void test_authenticity(void)
{
    ota_manifest_t m = manifest(OTA_IMAGE_ESP32);
    ota_policy_t p = policy(); uint8_t canonical[OTA_MANIFEST_WIRE_SIZE];
    assert(ota_manifest_encode(&m, canonical) == ESP_OK);
    assert(!memcmp(canonical, esp_canonical, sizeof canonical));
    assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) == ESP_OK);
    for (size_t i = 0; i < sizeof m.signature / 2; ++i) {
        m.signature[i] ^= 1;
        assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) != ESP_OK);
        m.signature[i] ^= 1;
    }
    m.sha256[0] ^= 1;
    assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) != ESP_OK);
    m = manifest(OTA_IMAGE_ESP32); m.url[20] ^= 1;
    assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) != ESP_OK);
    m = manifest(OTA_IMAGE_ESP32); m.release_counter = 3;
    assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) != ESP_OK);
    m = manifest(OTA_IMAGE_ESP32); m.target[sizeof m.target - 1] = 'x';
    assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) != ESP_OK);
    m = manifest(OTA_IMAGE_ESP32); p.running_release = 2;
    assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) == ESP_ERR_INVALID_VERSION);
    p = policy(); p.target = "wrong-board";
    assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) == ESP_ERR_INVALID_VERSION);
    p = policy(); p.public_key_pem = "not a key";
    assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) != ESP_OK);
    p = policy(); assert(ota_manifest_verify(&m, &p, OTA_IMAGE_ADH) != ESP_OK);
    assert(ota_digest_verify(test_image, sizeof test_image, m.sha256) == ESP_OK);
    assert(ota_digest_verify(test_image, sizeof test_image - 1, m.sha256) != ESP_OK);
    puts("PASS canonical manifest, real RSA signatures, tamper/target/replay/hash rejection");
}
static void test_ota(void)
{
    ota_manifest_t m = manifest(OTA_IMAGE_ESP32); ota_policy_t p = policy();
    bool rejected = true;
    reset(); assert(ota_manager_install(&m, &p, &transport, &maintenance, &rejected) == ESP_OK);
    assert(!rejected && rsa_verifications == 1);
    assert(boots == 1 && writes > 0 && closes == 1 && releases == 1 && !locked && !aborts);
    for (int f = FAIL_OPEN; f <= FAIL_DIGEST; ++f) {
        reset(); failure = f;
        rejected = true;
        assert(ota_manager_install(&m, &p, &transport, &maintenance, &rejected) != ESP_OK);
        assert(!rejected && rsa_verifications == 1);
        assert(boots == (f == FAIL_SET_BOOT) && !locked && releases == 1);
        assert(closes == (f != FAIL_OPEN));
        if (f == FAIL_BEGIN || f == FAIL_READ || f == FAIL_WRITE || f >= FAIL_STALE) assert(aborts == 1);
        else assert(aborts == 0);
    }
    /* Every caller reaches the same manifest authority before any side effect. */
    for (int invalid = 0; invalid < 7; ++invalid) {
        m = manifest(OTA_IMAGE_ESP32);
        if (invalid == 0) m.signature[0] ^= 1;
        if (invalid == 1) strcpy(m.target, "wrong-board");
        if (invalid == 2) ++m.model;
        if (invalid == 3) m.release_counter = p.running_release;
        if (invalid == 4) m.image_size = p.max_image_size + 1;
        if (invalid == 5) m.kind = OTA_IMAGE_ADH;
        if (invalid == 6) m.target[sizeof m.target - 1] = 'x';
        reset(); rejected = false;
        assert(ota_manager_install(&m, &p, &transport, &maintenance, &rejected) != ESP_OK);
        assert(rejected && !locks && !opens && !writes && !boots);
        assert(rsa_verifications == (invalid == 0));
    }
    m = manifest(OTA_IMAGE_ESP32);
    reset(); rejected = true;
    assert(ota_manager_install(&m, &p, NULL, &maintenance, &rejected) == ESP_ERR_INVALID_ARG);
    assert(!rejected && !rsa_verifications && !locks && !opens);
    reset(); busy = 1;
    assert(ota_manager_install(&m, &p, &transport, &maintenance, NULL) == ESP_ERR_TIMEOUT);
    assert(!opens && !boots && !releases);
    reset(); flash_size = 4 * 1024 * 1024;
    assert(ota_manager_install(&m, &p, &transport, &maintenance, NULL) == ESP_ERR_INVALID_SIZE);
    assert(!opens && !locks);
    reset(); slot_missing = 1;
    assert(ota_manager_install(&m, &p, &transport, &maintenance, NULL) == ESP_ERR_INVALID_SIZE);
    reset(); pending_state = 1;
    assert(ota_manager_install(&m, &p, &transport, &maintenance, NULL) == ESP_ERR_INVALID_STATE);
    assert(ota_manager_confirm_health(true) == ESP_OK && validations == 1);
    assert(ota_manager_confirm_health(false) == ESP_OK && rollbacks == 1);
    reset(); assert(ota_manager_confirm_health(true) == ESP_OK && validations == 0);
    puts("PASS OTA streaming/abort/boot-commit ordering/generation/size/lock/rollback faults");
}
static adh_isp_t isp;
static unsigned char device_flash[ADH_ISP_MAX_IMAGE];
static int calls, fail_call, cancel_call, reboots;
static esp_err_t sim_step(void)
{
    ++calls;
    if (calls == cancel_call) adh_isp_cancel(&isp);
    return calls == fail_call ? ESP_ERR_TIMEOUT : ESP_OK;
}
static esp_err_t sim_enter(void *ctx) { (void)ctx; return sim_step(); }
static esp_err_t sim_identify(void *ctx, uint32_t model)
{ (void)ctx; assert(model == 100); return sim_step(); }
static esp_err_t sim_erase(void *ctx)
{ (void)ctx; memset(device_flash, 0xff, sizeof device_flash); return sim_step(); }
static esp_err_t sim_write(void *ctx, size_t offset, const void *bytes, size_t n)
{ (void)ctx; assert(offset + n <= sizeof device_flash); memcpy(device_flash + offset, bytes, n); return sim_step(); }
static esp_err_t sim_verify(void *ctx, const uint8_t digest[32])
{ (void)ctx; assert(ota_digest_verify(device_flash, sizeof test_image, digest) == ESP_OK); return sim_step(); }
static esp_err_t sim_reboot(void *ctx) { (void)ctx; ++reboots; return sim_step(); }
static void test_isp(void)
{
    ota_manifest_t m = manifest(OTA_IMAGE_ADH); ota_policy_t p = policy();
    adh_isp_preflight_t pf = {.supply_safe = true, .outputs_inhibited = true,
                              .target_identity_verified = true, .target_model = 100};
    adh_isp_sim_device_t sim = {.enter = sim_enter, .identify = sim_identify, .erase = sim_erase,
                               .write = sim_write, .verify = sim_verify, .reboot = sim_reboot};
    reset(); adh_isp_init(&isp);
    assert(adh_isp_run(&isp, &m, &p, test_image, sizeof test_image, &pf, &maintenance) == ESP_ERR_NOT_SUPPORTED);
    assert(isp.status.state == ADH_ISP_REJECTED && !locks && !calls);
    adh_isp_init(&isp); pf.outputs_inhibited = false;
    assert(adh_isp_simulate(&isp, &m, &p, test_image, sizeof test_image, &pf, &maintenance, &sim) != ESP_OK);
    assert(!locks); pf.outputs_inhibited = true;
    adh_isp_init(&isp); m.signature[0] ^= 1;
    assert(adh_isp_simulate(&isp, &m, &p, test_image, sizeof test_image, &pf, &maintenance, &sim) != ESP_OK);
    assert(!locks); m = manifest(OTA_IMAGE_ADH);
    calls = fail_call = cancel_call = reboots = 0; adh_isp_init(&isp);
    assert(adh_isp_simulate(&isp, &m, &p, test_image, sizeof test_image, &pf, &maintenance, &sim) == ESP_OK);
    assert(isp.status.state == ADH_ISP_COMPLETE && isp.status.programmed == sizeof test_image && reboots == 1);
    int total_calls = calls;
    for (int i = 1; i <= total_calls; ++i) {
        reset(); calls = reboots = cancel_call = 0; fail_call = i; adh_isp_init(&isp);
        assert(adh_isp_simulate(&isp, &m, &p, test_image, sizeof test_image, &pf, &maintenance, &sim) == ESP_ERR_TIMEOUT);
        assert(calls == i && isp.status.state == ADH_ISP_FAILED && !locked && releases == 1);
    }
    reset(); calls = reboots = fail_call = 0; cancel_call = 4; adh_isp_init(&isp);
    assert(adh_isp_simulate(&isp, &m, &p, test_image, sizeof test_image, &pf, &maintenance, &sim) != ESP_OK);
    assert(isp.status.state == ADH_ISP_CANCELLED && !reboots && !locked && releases == 1);
    assert(adh_isp_simulate(&isp, &m, &p, test_image, sizeof test_image, &pf, &maintenance, &sim) == ESP_ERR_INVALID_STATE);
    for (int i = 1; i <= total_calls; ++i) {
        reset(); calls = reboots = fail_call = 0; cancel_call = i; adh_isp_init(&isp);
        assert(adh_isp_simulate(&isp, &m, &p, test_image, sizeof test_image, &pf, &maintenance, &sim) != ESP_OK);
        assert(calls == i && isp.status.state == ADH_ISP_CANCELLED && !locked && releases == 1);
    }
    puts("PASS production ISP fail-closed, full simulated programming/verify and every-stage failure/cancel");
}
static char service_response[3072];
static int service_posts, service_restarts, session_ok = 1, session_legacy, expire_post;
static int event_submits, event_appends;
static char last_ota_event[256];
static void check_event(uint16_t type, const void *payload, size_t size)
{
    assert(type == RUNTIME_EVENT_OTA && size < sizeof last_ota_event);
    memcpy(last_ota_event, payload, size); last_ota_event[size] = 0;
    assert(strstr(last_ota_event, "\"boot_health_confirmed\":false"));
    ota_service_status_t snapshot; ota_service_status(&snapshot);
    if (strstr(last_ota_event, "install_started")) assert(!strcmp(snapshot.phase, "installing"));
    cJSON *root = cJSON_Parse(last_ota_event); assert(root); cJSON_Delete(root);
}
esp_err_t event_journal_submit(uint16_t type, const void *payload, size_t size, uint64_t uptime)
{
    (void)uptime; check_event(type, payload, size); ++event_submits; return ESP_OK;
}
esp_err_t event_journal_append(uint16_t type, const void *payload, size_t size, uint64_t uptime,
                              event_journal_record_t *record)
{
    (void)uptime; (void)record; check_event(type, payload, size); ++event_appends;
    /* Simulate a full journal: update must not replay or claim event durable. */
    return ESP_ERR_NO_MEM;
}
static int64_t clock_us;
bool server_session_ready(void) { return session_ok != 0; }
bool server_session_legacy_mode(void) { return session_legacy != 0; }
uint32_t server_session_generation(void) { return 42; }
bool server_session_command_allowed(uint32_t gen) { return gen == 42 && session_ok; }
static network_transport_t test_route = NETWORK_CELLULAR;
network_transport_t network_manager_transport(void) { return test_route; }
bool network_manager_is_current(uint32_t gen) { return gen == 42 && generation_current; }
static void progress_download(void)
{
    if (!pos && download_progress_mode) {
        clock_us += 130LL * 1000000; /* beyond the maximum 120-second command lease */
        session_ok = 0;
        if (download_progress_mode == 2) generation_current = 0;
        if (download_progress_mode == 3) stale = 1;
    }
}
const char *server_session_id(void) { return "test-session"; }
esp_err_t server_session_post(const char *op, const char *json, char *reply, unsigned capacity)
{
    assert(!strcmp(op, "firmware/manifest")); assert(strstr(json, "test-session"));
    ota_service_status_t snapshot; ota_service_status(&snapshot);
    assert(snapshot.enabled && !strcmp(snapshot.phase, "querying"));
    assert(strlen(service_response) < capacity); strcpy(reply, service_response); ++service_posts;
    if (expire_post) session_ok = 0;
    return ESP_OK;
}
ota_transport_t https_ota_transport(void) { return transport; }
esp_err_t adh_local_maintenance_acquire(void)
{
    esp_err_t e = acquire(NULL);
    if (lose_lease_in_acquire) session_ok = 0;
    return e;
}
void adh_local_maintenance_release(void) { release(NULL); }
void esp_restart(void)
{
    assert(event_appends > 0 && strstr(last_ota_event, "boot_partition_committed"));
    ota_service_status_t snapshot; ota_service_status(&snapshot);
    assert(!strcmp(snapshot.phase, "boot_committed") && snapshot.last_result == ESP_OK);
    ++service_restarts;
}
int64_t esp_timer_get_time(void) { return clock_us; }
static void hex_encode(char *out, const unsigned char *data, size_t n)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) { out[i*2] = hex[data[i] >> 4]; out[i*2+1] = hex[data[i] & 15]; }
    out[n*2] = 0;
}
static void manifest_json_for(const ota_manifest_t *m)
{
    char digest[65], sig[OTA_SIGNATURE_MAX * 2 + 1];
    hex_encode(digest, m->sha256, 32); hex_encode(sig, m->signature, m->signature_size);
    int n = snprintf(service_response, sizeof service_response,
        "{\"schema\":1,\"available\":true,\"manifest\":{\"kind\":%u,\"release_counter\":%u,"
        "\"image_size\":%u,\"model\":%u,\"target\":\"%s\",\"version\":\"%s\","
        "\"url\":\"%s\",\"sha256\":\"%s\",\"signature\":\"%s\"}}",
        (unsigned)m->kind, (unsigned)m->release_counter, (unsigned)m->image_size,
        (unsigned)m->model, m->target, m->version, m->url, digest, sig);
    assert(n > 0 && (size_t)n < sizeof service_response);
}
static void manifest_json(void)
{
    ota_manifest_t m = manifest(OTA_IMAGE_ESP32);
    manifest_json_for(&m);
}
static void test_service(void)
{
    ota_manifest_t m; ota_policy_t p = policy(); bool available;
    manifest_json();
    assert(ota_service_parse_manifest(service_response, strlen(service_response), &available, &m) == ESP_OK);
    assert(available && ota_manifest_verify(&m, &p, OTA_IMAGE_ESP32) == ESP_OK);
    assert(ota_service_parse_manifest(service_response, strlen(service_response) - 1, &available, &m) != ESP_OK);
    const char *bad[] = {
        "{\"schema\":1,\"schema\":1,\"available\":false}",
        "{\"schema\":1,\"available\":false}garbage",
        "{\"schema\":1.5,\"available\":false}",
        "{\"schema\":1,\"available\":\"false\"}",
        "{\"schema\":1,\"available\":false,\"hidden\":\"a\\u0000b\"}",
        "{\"schema\":1,\"available\":false,\"x\":[[[[[[[[[[0]]]]]]]]]]}"
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i)
        assert(ota_service_parse_manifest(bad[i], strlen(bad[i]), &available, &m) != ESP_OK);
    ota_service_status_t snapshot;
    ota_service_status(&snapshot); ota_service_status(NULL);
    assert(snapshot.enabled && !strcmp(snapshot.phase, "idle") && snapshot.running_release == 1 && !snapshot.last_check_ms);
    reset(); manifest_json(); clock_us = 1000000;
    assert(ota_service_tick() == ESP_OK && service_posts == 1 && service_restarts == 1 && boots == 1);
    assert(event_submits == 1 && event_appends == 1 && rsa_verifications == 1);
    ota_service_status(&snapshot);
    assert(!strcmp(snapshot.phase, "boot_committed") && snapshot.last_result == ESP_OK && snapshot.last_check_ms == 1000);
    assert(ota_service_tick() == ESP_OK && service_posts == 1); /* retry throttle */
    clock_us += 301LL * 1000000; reset(); expire_post = 1;
    assert(ota_service_tick() == ESP_ERR_INVALID_STATE && service_posts == 2 && !locks && !boots);
    ota_service_status(&snapshot);
    assert(!strcmp(snapshot.phase, "query_failed") && snapshot.last_result == ESP_ERR_INVALID_STATE && snapshot.last_check_ms == (uint64_t)(clock_us / 1000));
    expire_post = 0; session_ok = 1; session_legacy = 1; clock_us += 301LL * 1000000;
    assert(ota_service_tick() == ESP_ERR_INVALID_STATE && service_posts == 2);
    ota_service_status(&snapshot); assert(!strcmp(snapshot.phase, "waiting_session"));
    session_legacy = 0;
    strcpy(service_response, "{\"schema\":1,\"available\":false}");
    assert(ota_service_tick() == ESP_OK && service_posts == 3);
    clock_us += 301LL * 1000000;
    assert(ota_service_tick() == ESP_OK && service_posts == 3); /* hourly no-update throttle */
    ota_service_status(&snapshot);
    assert(!strcmp(snapshot.phase, "no_update") && snapshot.last_result == ESP_OK);
    uint64_t last_check = snapshot.last_check_ms;
    assert(ota_service_tick() == ESP_OK); ota_service_status(&snapshot);
    assert(snapshot.last_check_ms == last_check && !strcmp(snapshot.phase, "no_update"));
    test_route = NETWORK_ETHERNET; /* last cellular check was 301 seconds ago */
    assert(ota_service_tick() == ESP_OK && service_posts == 4);
    clock_us += 299LL * 1000000;
    assert(ota_service_tick() == ESP_OK && service_posts == 4);
    clock_us += 1000000;
    assert(ota_service_tick() == ESP_OK && service_posts == 5);
    test_route = NETWORK_CELLULAR;
    clock_us += 3599LL * 1000000;
    assert(ota_service_tick() == ESP_OK && service_posts == 5);
    clock_us += 1000000; reset(); manifest_json(); failure = FAIL_READ;
    assert(ota_service_tick() != ESP_OK);
    ota_service_status(&snapshot);
    assert(!strcmp(snapshot.phase, "install_failed") && snapshot.last_result != ESP_OK && !boots);
    clock_us += 301LL * 1000000; reset(); manifest_json();
    char *signature = strstr(service_response, "\"signature\":\""); assert(signature);
    signature += strlen("\"signature\":\""); *signature = *signature == 'a' ? 'b' : 'a';
    assert(ota_service_tick() != ESP_OK);
    ota_service_status(&snapshot);
    assert(!strcmp(snapshot.phase, "manifest_rejected") && snapshot.last_result != ESP_OK && !locks && !boots);
    assert(rsa_verifications == 1 && strstr(last_ota_event, "manifest_rejected"));
    for (int invalid = 0; invalid < 4; ++invalid) {
        m = manifest(OTA_IMAGE_ESP32);
        if (invalid == 0) strcpy(m.target, "wrong-board");
        if (invalid == 1) ++m.model;
        if (invalid == 2) m.release_counter = 1;
        if (invalid == 3) m.image_size = 0x200001;
        clock_us += 301LL * 1000000; reset(); manifest_json_for(&m);
        assert(ota_service_tick() == ESP_ERR_INVALID_VERSION);
        ota_service_status(&snapshot);
        assert(!strcmp(snapshot.phase, "manifest_rejected") && !rsa_verifications);
        assert(strstr(last_ota_event, "manifest_rejected") && !locks && !opens && !boots);
    }
    /* Signature failure and image digest failure share INVALID_CRC, not a phase. */
    clock_us += 301LL * 1000000; reset(); manifest_json(); failure = FAIL_DIGEST;
    assert(ota_service_tick() == ESP_ERR_INVALID_CRC);
    ota_service_status(&snapshot);
    assert(!strcmp(snapshot.phase, "install_failed") && rsa_verifications == 1);
    assert(strstr(last_ota_event, "install_failed") && !boots && aborts == 1 && releases == 1);
    const struct { const char *key, *json; } malformed[] = {
        {"kind", "2"}, {"image_size", "1.5"}, {"model", "4294967296"},
        {"target", "\"123456789012345678901234567890123456789012345678\""},
        {"version", "false"}, {"signature", "\"abc\""}, {"sha256", "\"00\""}
    };
    for (size_t i = 0; i < sizeof malformed / sizeof malformed[0]; ++i) {
        clock_us += 301LL * 1000000; reset(); manifest_json();
        cJSON *root = cJSON_Parse(service_response); assert(root);
        cJSON *object = cJSON_GetObjectItemCaseSensitive(root, "manifest"); assert(object);
        cJSON *value = cJSON_Parse(malformed[i].json); assert(value);
        assert(cJSON_ReplaceItemInObjectCaseSensitive(object, malformed[i].key, value));
        char *json = cJSON_PrintUnformatted(root); assert(json && strlen(json) < sizeof service_response);
        strcpy(service_response, json); cJSON_free(json); cJSON_Delete(root);
        assert(ota_service_tick() != ESP_OK);
        ota_service_status(&snapshot);
        assert(!strcmp(snapshot.phase, "manifest_rejected") && !rsa_verifications && !locks && !opens);
        assert(strstr(last_ota_event, "manifest_decode_failed"));
    }
    clock_us += 301LL * 1000000; reset(); manifest_json();
    char *digest = strstr(service_response, "\"sha256\":\""); assert(digest);
    digest += strlen("\"sha256\":\""); *digest = 'G';
    assert(ota_service_tick() != ESP_OK && !rsa_verifications && !locks);
    assert(strstr(last_ota_event, "manifest_decode_failed"));
    clock_us += 301LL * 1000000; reset(); manifest_json();
    signature = strstr(service_response, "\"signature\":\""); assert(signature);
    signature += strlen("\"signature\":\""); *signature = 'A';
    assert(ota_service_tick() != ESP_OK && !rsa_verifications && !locks);
    assert(strstr(last_ota_event, "manifest_decode_failed"));
    puts("PASS single installer RSA authority; manifest policy/signature rejection vs image SHA install failure");
    /* A synchronous cellular download cannot renew the short command lease.
     * Once authorized/opened it retains only the original network generation
     * and bounded underlying stream, never physical-command authorization. */
    for (int mode = 1; mode <= 3; ++mode) {
        clock_us += 301LL * 1000000; reset(); manifest_json();
        session_ok = 1; generation_current = 1; download_progress_mode = mode;
        esp_err_t e = ota_service_tick();
        if (mode == 1) assert(e == ESP_OK && boots == 1 && !aborts && !session_ok);
        else assert(e != ESP_OK && !boots && aborts == 1);
        assert(closes == 1 && releases == 1 && !locked);
        download_progress_mode = 0;
    }
    clock_us += 301LL * 1000000; reset(); manifest_json();
    session_ok = 1; generation_current = 1; lose_lease_in_acquire = 1;
    assert(ota_service_tick() != ESP_OK && !opens && !boots && releases == 1 && !locked);
    lose_lease_in_acquire = 0;
    puts("PASS OTA survives 130s command-lease expiry; generation/stream loss aborts; unauthorized open sends no GET");
    puts("PASS strict JSON/NUL/depth validation and real manifest-poll/install/reboot service flow");
    puts("PASS truthful OTA getter observes query/install/commit/failure/no-update and throttle preserves last check");
}
int main(void)
{
    test_authenticity(); test_ota(); test_isp(); test_service();
    puts("ALL OTA/ISP HOST TESTS PASSED"); return 0;
}
