/* SDK-boundary mocks only; boot_main.h contains actual current main.c bodies. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int esp_err_t;
enum { ESP_OK, ESP_FAIL, ESP_ERR_NOT_FOUND, ESP_ERR_INVALID_STATE, ESP_ERR_NVS_NOT_FOUND,
    LED_BOOT = 10, CONFIG_STORE_SCHEMA = 2, RUNTIME_EVENT_BOOT = 1 };
#define ESP_LOGE(tag_, ...) do { (void)(tag_); if (0) printf(__VA_ARGS__); } while (0)
#define ESP_LOGW(tag_, ...) ESP_LOGE(tag_, __VA_ARGS__)
static const char *esp_err_to_name(esp_err_t e) { (void)e; return "mock"; }
enum boundary { RNG, LED, STORAGE, CONFIG_PARTITION, CONFIG_INIT, EVENTS,
    EVENT_APPEND, ADH_RUNTIME, CONTROLLER, WIFI, SERVER, CONSOLE, OTA_STATE,
    OTA_CONFIRM, ERP_ACTIVATE, HTTP_START, PROVISION, BOUNDARY_COUNT };
static esp_err_t errors[BOUNDARY_COUNT];
static bool pending, radio_active, private_lab, token_valid, health_confirmed;
static bool last_health;
static unsigned confirm_calls, server_calls, activate_calls, http_calls, publish_calls, entropy_notices;
static unsigned provision_calls, provision_activations;
static bool portal_active;
static char trace[128]; static size_t trace_used;
static void mark(char c) { assert(trace_used + 1 < sizeof trace); trace[trace_used++] = c; trace[trace_used] = 0; }
static void engineering_signature_print(void) { mark('I'); }
static esp_err_t runtime_random_init(void) { mark('R'); return errors[RNG]; }
static void runtime_random_wifi_started(bool active) { assert(active == radio_active); ++entropy_notices; mark('Q'); }
static esp_err_t led_status_start(void) { mark('L'); return errors[LED]; }
static void led_status_post(int e) { assert(e == LED_BOOT); }
static esp_err_t nvs_flash_init(void) { mark('N'); return errors[STORAGE]; }
static esp_err_t nvs_flash_init_partition(const char *name) { assert(!strcmp(name, "gateway_cfg")); mark('P'); return errors[CONFIG_PARTITION]; }
static esp_err_t config_store_init(void) { mark('C'); return errors[CONFIG_INIT]; }
static uint32_t config_store_revision(void) { return 1; }
static esp_err_t config_store_get_u16(const char *ns, const char *key, uint16_t *out)
{
    assert(!strcmp(ns, "local_cfg"));
    if (!strcmp(key, "usb_vid")) *out = 0x1a86;
    else { assert(!strcmp(key, "usb_pid")); *out = 0x7523; }
    return ESP_OK;
}
static esp_err_t config_store_get_u8(const char *ns, const char *key, uint8_t *out)
{
    assert(!strcmp(ns, "local_cfg"));
    if (!strcmp(key, "usb_probe")) return ESP_ERR_NVS_NOT_FOUND;
    assert(!strcmp(key, "usb_if")); *out = 0; return ESP_OK;
}
static bool config_store_private_lab_enabled(void) { mark('T'); return private_lab; }
static esp_err_t config_store_get_str(const char *ns, const char *key, char *out, size_t *size)
{
    assert(!strcmp(ns, "local_cfg") && !strcmp(key, "token"));
    if (!token_valid) return ESP_ERR_NOT_FOUND;
    assert(*size >= 65); memset(out, 'a', 64); out[64] = 0; *size = 65; return ESP_OK;
}
static esp_err_t event_journal_init(void) { mark('E'); return errors[EVENTS]; }
static esp_err_t event_journal_append(unsigned event, const char *payload, size_t size, uint64_t uptime, void *id)
{ assert(event == RUNTIME_EVENT_BOOT && payload && size && !id && uptime == 1000); mark('B'); return errors[EVENT_APPEND]; }
static int esp_reset_reason(void) { return 1; }
static int64_t esp_timer_get_time(void) { return 1000000; }
static esp_err_t adh_local_start(void) { mark('D'); return errors[ADH_RUNTIME]; }
static esp_err_t hx118_host_start(uint16_t vid, uint16_t pid, uint8_t interface)
{ assert(vid == 0x1a86 && pid == 0x7523 && interface == 0); mark('U'); return errors[CONTROLLER]; }
static esp_err_t hx118_host_probe(uint16_t vid, uint16_t pid)
{ (void)vid; (void)pid; assert(!"unexpected probe path"); return ESP_FAIL; }
static esp_err_t wifi_link_start(void) { mark('W'); return errors[WIFI]; }
static bool wifi_link_radio_active(void) { return radio_active; }
static esp_err_t erp_worker_start(void) { mark('S'); ++server_calls; return errors[SERVER]; }
static esp_err_t serial_console_start(void) { mark('O'); return errors[CONSOLE]; }
static esp_err_t wifi_provisioning_start(bool controller_started,uint32_t startup_revision)
{ assert(startup_revision==1);assert(controller_started==(errors[ADH_RUNTIME]==ESP_OK)); ++provision_calls;mark('V');return errors[PROVISION]; }
static void wifi_provisioning_activate(void)
{ assert(!pending||health_confirmed);++provision_activations;mark('v'); }
static bool wifi_provisioning_active(void) {return portal_active;}
static esp_err_t ota_manager_pending(bool *out) { mark('?'); *out = pending; return errors[OTA_STATE]; }
static esp_err_t ota_manager_confirm_health(bool healthy)
{
    mark(healthy ? 'H' : 'F'); ++confirm_calls; last_health = healthy;
    if (healthy && errors[OTA_CONFIRM] == ESP_OK) health_confirmed = true;
    return errors[OTA_CONFIRM]; /* false may return in mock: main must still stop */
}
static esp_err_t erp_worker_activate(void)
{ assert(!pending || health_confirmed); mark('A'); ++activate_calls; return errors[ERP_ACTIVATE]; }
static esp_err_t local_http_start(const char *token)
{ assert(!pending || health_confirmed); assert(strlen(token) == 64); mark('h'); ++http_calls; return errors[HTTP_START]; }
static void wifi_link_publish_http(void) { mark('p'); ++publish_calls; }
#include "boot_main.h"

static void reset(void)
{
    memset(errors, 0, sizeof errors); memset(trace, 0, sizeof trace); trace_used = 0;
    pending = radio_active = private_lab = token_valid = true;
    health_confirmed = last_health = false;
    confirm_calls = server_calls = activate_calls = http_calls = publish_calls = entropy_notices = 0;
    provision_calls=provision_activations=0;portal_active=false;
}
static size_t position(char c)
{ const char *p = strchr(trace, c); assert(p); return (size_t)(p - trace); }
static void no_entries(void) { assert(activate_calls == 0 && http_calls == 0 && publish_calls == 0 && provision_activations == 0); }
static void enabled(void) { assert(activate_calls == 1 && http_calls == 1 && publish_calls == 1); }
int main(void)
{
    reset(); app_main(); enabled();
    assert(confirm_calls == 1 && last_health && health_confirmed);
    assert(position('S') < position('H') && position('H') < position('A') && position('H') < position('h'));
    assert(position('T') < position('O')); /* credentials loaded before writable console */
    printf("PASS actual Combined pending boot: allocation-before-health, control-after-confirm trace=%s\n", trace);

    assert(position('S')<position('V')&&position('O')<position('V')&&position('V')<position('H')&&position('H')<position('v'));
    const enum boundary unhealthy[] = {STORAGE, EVENTS, ADH_RUNTIME, SERVER, CONSOLE, PROVISION};
    for (unsigned i = 0; i < sizeof unhealthy / sizeof unhealthy[0]; ++i) {
        reset(); errors[unhealthy[i]] = ESP_FAIL; app_main(); no_entries();
        assert(confirm_calls == 1 && !last_health && !health_confirmed && !strchr(trace, 'H'));
    }
    reset(); errors[OTA_CONFIRM] = ESP_FAIL; app_main(); no_entries();
    assert(confirm_calls == 1 && last_health && !health_confirmed && server_calls == 1);
    reset(); errors[OTA_STATE] = ESP_FAIL; app_main(); no_entries(); assert(confirm_calls == 0);
    puts("PASS health=false/confirm-error/state-error: no ERP activation or HTTP even if rollback call returns");

    reset(); errors[RNG] = ESP_FAIL; app_main(); no_entries();
    assert(!strcmp(trace, "IRF") && confirm_calls == 1 && !last_health && server_calls == 0);
    reset(); errors[WIFI] = ESP_FAIL; radio_active = true; app_main(); no_entries();
    assert(confirm_calls == 1 && !last_health && server_calls == 0 && entropy_notices == 0);
    reset(); errors[CONFIG_PARTITION] = ESP_FAIL; app_main(); no_entries();
    assert(confirm_calls == 1 && !last_health && server_calls == 0);
    reset(); errors[CONFIG_INIT] = ESP_FAIL; app_main(); no_entries();
    assert(confirm_calls == 1 && !last_health && server_calls == 0);
    puts("PASS RNG/config failures and partially active failed RF startup fail closed");

    reset(); pending = false; app_main(); enabled(); assert(confirm_calls == 0 && !health_confirmed);
    assert(position('?') < position('A') && position('?') < position('h'));
    reset(); errors[CONTROLLER] = ESP_ERR_NOT_FOUND; app_main(); enabled();
    assert(confirm_calls == 1 && last_health); /* absent peripheral != unhealthy software */
    reset(); errors[WIFI] = ESP_ERR_NOT_FOUND; radio_active = false; app_main(); enabled();
    assert(confirm_calls == 1 && last_health && entropy_notices == 1);
    puts("PASS nonpending normal startup and absent controller/network do not falsely fail software health");

    reset(); private_lab = false; app_main(); assert(activate_calls == 1 && http_calls == 0);
    reset(); token_valid = false; app_main(); assert(activate_calls == 1 && http_calls == 0);
    puts("PASS local HTTP still requires explicit private-lab gate and provisioned credential");
    reset();pending=false;errors[PROVISION]=ESP_FAIL;app_main();no_entries();assert(confirm_calls==0);
    reset();portal_active=true;radio_active=false;errors[WIFI]=ESP_ERR_NVS_NOT_FOUND;app_main();
    assert(last_health&&health_confirmed&&provision_activations==1&&activate_calls==1&&http_calls==0);
    puts("PASS provisioning initialization before health, physical entry only after health, first-use AP excludes local control HTTP, failed lifecycle never activates controls");
    return 0;
}
