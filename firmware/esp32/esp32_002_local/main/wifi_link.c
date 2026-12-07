#include "wifi_link.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "led_status.h"
#include "config_store.h"
#include "network_manager.h"
#include "event_journal.h"
#include "runtime_events.h"
#include "runtime_random.h"
#include "esp_timer.h"

static const char *TAG = "wifi_link";
ESP_EVENT_DEFINE_BASE(WIFI_SETUP_FENCE);
static esp_netif_t *sta, *ap_netif;
static EventGroupHandle_t events;
static SemaphoreHandle_t connect_gate;
static TaskHandle_t setup_owner;
static const EventBits_t connected_ip = BIT0, retry = BIT1, fence_done = BIT2;
static const EventBits_t setup_changed = BIT3, scan_done = BIT4;
static _Atomic uint32_t session, fence_ack;
static uint32_t fence_sequence;
static atomic_bool http_ready, radio_active, provisioning, normal_enabled;
static atomic_bool candidate_live, candidate_associated, candidate_dhcp;
#if CONFIG_CAB_R1_WSS
/* The setup owner is the only writer of the attempt bit; the event loop acks
 * teardown even after the candidate epoch has already been invalidated. */
static bool candidate_attempt;
static atomic_bool candidate_disconnected;
#endif
static _Atomic int candidate_failure;
static bool driver_initialized, wifi_registered, ip_registered, fence_registered;
static bool reconnect_created, ap_running, previous_http_ready;
static uint32_t sequence, previous_address, candidate_epoch, candidate_address;
static char candidate_ssid[33];
static uint8_t candidate_bssid[6];

/* Only task context enters this mux. SDK/event-loop work is always outside. */
static portMUX_TYPE session_mux = portMUX_INITIALIZER_UNLOCKED;
void wifi_link_session_lock(void) { portENTER_CRITICAL(&session_mux); }
void wifi_link_session_unlock(void) { portEXIT_CRITICAL(&session_mux); }
uint32_t wifi_link_session_locked(void)
{
#if CONFIG_CAB_R1_WSS
    /* Network Manager must not select a temporary provisioning STA. The direct
     * transport getter below still exposes its narrowly scoped physical epoch. */
    if (atomic_load(&provisioning)) return 0;
#else
    if (atomic_load(&provisioning) && !atomic_load(&candidate_live)) return 0;
#endif
    return atomic_load(&session);
}
static void publish_locked(uint32_t epoch)
{
    atomic_store(&session, epoch);
#if CONFIG_CAB_ERP_GATEWAY
    /* Atomic-only: no callbacks, SDK, event groups, logging, or lock nesting. */
    network_manager_wifi_changed_locked();
#endif
}
/* Validity flags and clearing the old epoch are one publication. -1 keeps flag. */
static void validity_clear(int setup, int live)
{
    wifi_link_session_lock();
    if (setup >= 0) atomic_store(&provisioning, setup != 0);
    if (live >= 0) atomic_store(&candidate_live, live != 0);
#if CONFIG_CAB_R1_WSS
    if (setup < 0 && atomic_load(&provisioning)) atomic_store(&session, 0);
    else
#endif
    publish_locked(0);
    wifi_link_session_unlock();
    if (events) xEventGroupClearBits(events, connected_ip);
}

bool wifi_link_radio_active(void) { return atomic_load(&radio_active); }

static uint32_t next_epoch(void)
{
    /* Caller holds session_mux. */
#if CONFIG_CAB_R1_WSS
    if (sequence == UINT32_MAX) return 0; /* Never reuse a fencing epoch. */
#endif
    if (++sequence == 0) ++sequence;
    return sequence;
}

static void invalidate(void)
{
    validity_clear(-1, -1);
}

/* Validate unicast IPv4 and a contiguous, non-/0/non-/32 subnet. No claim of
 * Internet reachability is made here; that belongs to the separate TLS probe. */
static bool usable_ip(const esp_netif_ip_info_t *ip)
{
    uint32_t a = esp_netif_htonl(ip->ip.addr), m = esp_netif_htonl(ip->netmask.addr);
    uint32_t host = a & ~m;
    unsigned first = a >> 24;
    return first != 0 && first != 127 && first < 224 && m != 0 && m != UINT32_MAX &&
           ((~m & (~m + 1)) == 0) && host != 0 && host != ~m;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_SETUP_FENCE) {
        if (data) atomic_store(&fence_ack, *(const uint32_t *)data);
        xEventGroupSetBits(events, fence_done);
        return;
    }
    if (atomic_load(&provisioning)) {
        if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
            xEventGroupSetBits(events, scan_done);
            return;
        }
#if CONFIG_CAB_R1_WSS
        if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
            atomic_store(&candidate_disconnected, true);
            /* Owner may be draining an invalidated attempt. */
            if (!atomic_load(&candidate_live)) {
                xEventGroupSetBits(events, setup_changed);
                return;
            }
        }
#endif
        /* Never stage provisioning events in the normal journal/LED/retry path.
         * A disconnect/stop and event-loop fence precede each new candidate;
         * START and stale DHCP alone can never mint a candidate epoch. */
        if (!atomic_load(&candidate_live)) return;
        if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED && data) {
            const wifi_event_sta_connected_t *ev = data;
            size_t n = strlen(candidate_ssid);
            if (ev->ssid_len != n || memcmp(ev->ssid, candidate_ssid, n)) return;
            memcpy(candidate_bssid, ev->bssid, sizeof candidate_bssid);
            atomic_store(&candidate_associated, true);
        } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
            int failure = WIFI_SETUP_DRIVER_ERROR;
            if (data) {
                unsigned reason = ((wifi_event_sta_disconnected_t *)data)->reason;
                if (reason == WIFI_REASON_AUTH_FAIL || reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                    reason == WIFI_REASON_HANDSHAKE_TIMEOUT || reason == WIFI_REASON_802_1X_AUTH_FAILED)
                    failure = WIFI_SETUP_AUTH_FAILED;
                else if (reason == WIFI_REASON_NO_AP_FOUND) failure = WIFI_SETUP_NO_AP;
            }
            atomic_store(&candidate_failure, failure);
            atomic_store(&candidate_dhcp, false);
            validity_clear(-1, 0);
        } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP && data &&
                   atomic_load(&candidate_associated)) {
            const ip_event_got_ip_t *ev = data;
            wifi_ap_record_t current;
            esp_netif_ip_info_t actual;
            if (ev->esp_netif != sta || !usable_ip(&ev->ip_info) ||
                esp_wifi_sta_get_ap_info(&current) != ESP_OK ||
                memcmp(current.bssid, candidate_bssid, sizeof candidate_bssid) ||
                esp_netif_get_ip_info(sta, &actual) != ESP_OK ||
                actual.ip.addr != ev->ip_info.ip.addr) return;
            if (atomic_load(&candidate_dhcp) && candidate_address != ev->ip_info.ip.addr) {
                atomic_store(&candidate_failure, WIFI_SETUP_DRIVER_ERROR);
                atomic_store(&candidate_dhcp, false);
                validity_clear(-1, 0);
                xEventGroupSetBits(events, setup_changed);
                return;
            }
            wifi_link_session_lock();
            bool live = atomic_load(&provisioning) && atomic_load(&candidate_live);
            if (live) {
                candidate_address = ev->ip_info.ip.addr;
                atomic_store(&candidate_dhcp, true);
#if CONFIG_CAB_R1_WSS
                atomic_store(&session, candidate_epoch);
#else
                publish_locked(candidate_epoch);
#endif
            }
            wifi_link_session_unlock();
            if (live) xEventGroupSetBits(events, connected_ip);
        } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
            atomic_store(&candidate_failure, WIFI_SETUP_DHCP_TIMEOUT);
            atomic_store(&candidate_dhcp, false);
            validity_clear(-1, 0);
        }
        xEventGroupSetBits(events, setup_changed);
        return;
    }
    if ((base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) ||
        (base == IP_EVENT && (id == IP_EVENT_STA_GOT_IP || id == IP_EVENT_STA_LOST_IP))) {
        char payload[80];
        int n = snprintf(payload, sizeof payload, "{\"ipAvailable\":%s}",
            base == IP_EVENT && id == IP_EVENT_STA_GOT_IP ? "true" : "false");
        esp_err_t error = event_journal_submit(RUNTIME_EVENT_WIFI, payload, (size_t)n, esp_timer_get_time()/1000);
        if (error != ESP_OK) ESP_LOGW(TAG, "event staging failed: %d", error);
    }
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
        invalidate();
        if (id == WIFI_EVENT_STA_DISCONNECTED && data)
            ESP_LOGW(TAG, "STA disconnected, reason=%u", (unsigned)((wifi_event_sta_disconnected_t *)data)->reason);
        xEventGroupSetBits(events, retry);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP && data) {
        const ip_event_got_ip_t *acquired = data;
        wifi_link_session_lock();
        bool first_ip = atomic_load(&session) == 0;
        bool normal = !atomic_load(&provisioning);
        if (normal && (first_ip || acquired->ip_info.ip.addr != previous_address)) {
            previous_address = acquired->ip_info.ip.addr;
            publish_locked(next_epoch());
        }
        wifi_link_session_unlock();
        if (!normal) return;
        xEventGroupClearBits(events, retry);
        xEventGroupSetBits(events, connected_ip);
        ESP_LOGI(TAG, "WIFI_STA=connected WIFI_IP=" IPSTR, IP2STR(&acquired->ip_info.ip));
        if (atomic_load(&http_ready)) ESP_LOGI(TAG, "LOCAL_HTTP=http://" IPSTR "/", IP2STR(&acquired->ip_info.ip));
        if (first_ip) led_status_post(LED_WIFI_IP);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        invalidate();
        ESP_LOGW(TAG, "WIFI_IP=unavailable");
    }
}

static void reconnect_task(void *arg)
{
    (void)arg;
    while (true) {
        xEventGroupWaitBits(events, retry, pdTRUE, pdFALSE, portMAX_DELAY);
        /* prepare takes the same mutex: no check/connect race can reconnect the
         * previous SSID after prepare has returned, even with a pending retry. */
        xSemaphoreTake(connect_gate, portMAX_DELAY);
        if (!atomic_load(&provisioning) && atomic_load(&normal_enabled) &&
            wifi_link_radio_active() && !(xEventGroupGetBits(events) & connected_ip)) {
            esp_err_t error = esp_wifi_connect();
            if (error != ESP_OK) {
                ESP_LOGW(TAG, "STA connect: %s", esp_err_to_name(error));
                xEventGroupSetBits(events, retry);
            }
        }
        xSemaphoreGive(connect_gate);
        vTaskDelay(pdMS_TO_TICKS(2500));
    }
}

uint32_t wifi_link_session(void)
{
    wifi_link_session_lock();
#if CONFIG_CAB_R1_WSS
    uint32_t epoch = atomic_load(&session);
#else
    uint32_t epoch = wifi_link_session_locked();
#endif
    wifi_link_session_unlock();
    return epoch;
}
bool wifi_link_has_ip(void) { return wifi_link_session() != 0; }
bool wifi_link_rssi(int *rssi)
{
    wifi_ap_record_t ap;
    if (!rssi || !wifi_link_session() || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return false;
    *rssi = ap.rssi;
    return true;
}
bool wifi_link_get_ip(char *out, size_t size)
{
    uint32_t epoch = wifi_link_session();
    if (!out || !size || !epoch) return false;
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(sta, &info) != ESP_OK || !info.ip.addr || epoch != wifi_link_session()) return false;
    int len = snprintf(out, size, IPSTR, IP2STR(&info.ip));
    return len > 0 && (size_t)len < size;
}
#if CONFIG_CAB_ETHERNET_W5500 || CONFIG_CAB_R1_WSS
esp_netif_t *wifi_link_netif(void) { return sta; }
esp_err_t wifi_link_get_ifname(char *out, size_t capacity)
{
    if (!out || capacity < 8) return ESP_ERR_INVALID_ARG;
    return sta && wifi_link_session() ? esp_netif_get_netif_impl_name(sta, out) : ESP_ERR_INVALID_STATE;
}
esp_err_t wifi_link_make_default(void)
{
    return sta && wifi_link_session() ? esp_netif_set_default_netif(sta) : ESP_ERR_INVALID_STATE;
}
#endif
void wifi_link_publish_http(void)
{
    atomic_store(&http_ready, true);
    char address[sizeof("255.255.255.255")];
    if (wifi_link_get_ip(address, sizeof address)) ESP_LOGI(TAG, "LOCAL_HTTP=http://%s/", address);
}

/* Retry-safe partial initialization, no second WiFi driver or network manager. */
static esp_err_t ensure_driver(void)
{
    if (driver_initialized && wifi_registered && ip_registered && fence_registered) return ESP_OK;
    esp_err_t error = esp_netif_init();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) return error;
    error = esp_event_loop_create_default();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) return error;
    if (!events) events = xEventGroupCreate();
    if (!connect_gate) connect_gate = xSemaphoreCreateMutex();
    if (!sta) sta = esp_netif_create_default_wifi_sta();
    if (!events || !connect_gate || !sta) return ESP_ERR_NO_MEM;
    if (!driver_initialized) {
        wifi_init_config_t attributes = WIFI_INIT_CONFIG_DEFAULT();
        error = esp_wifi_init(&attributes);
        if (error != ESP_OK) return error;
        driver_initialized = true;
    }
    error = esp_wifi_set_country_code("CN", true);
    if (error != ESP_OK) return error;
    error = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (error != ESP_OK) return error;
    if (!wifi_registered) {
        error = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
        if (error != ESP_OK) return error;
        wifi_registered = true;
    }
    if (!ip_registered) {
        error = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
        if (error != ESP_OK) return error;
        ip_registered = true;
    }
    if (!fence_registered) {
        error = esp_event_handler_register(WIFI_SETUP_FENCE, 0, wifi_event, NULL);
        if (error != ESP_OK) return error;
        fence_registered = true;
    }
    return ESP_OK;
}

static esp_err_t event_fence(void)
{
    uint32_t token = ++fence_sequence;
    xEventGroupClearBits(events, fence_done);
    esp_err_t error = esp_event_post(WIFI_SETUP_FENCE, 0, &token, sizeof token, pdMS_TO_TICKS(2000));
    if (error != ESP_OK) return error;
    int64_t deadline = esp_timer_get_time() + 2000000;
    /* A late fence from a previous timed-out call cannot satisfy this fence. */
    while (atomic_load(&fence_ack) != token) {
        int64_t remaining = deadline - esp_timer_get_time();
        if (remaining <= 0) return ESP_ERR_TIMEOUT;
        TickType_t ticks = pdMS_TO_TICKS((uint32_t)((remaining + 999) / 1000));
        xEventGroupWaitBits(events, fence_done, pdTRUE, pdFALSE, ticks ? ticks : 1);
    }
    return ESP_OK;
}

static esp_err_t radio_stop(void)
{
    validity_clear(-1, 0);
    esp_err_t stopped = ESP_OK;
    if (atomic_load(&radio_active)) {
        stopped = esp_wifi_stop();
        if (stopped == ESP_OK) {
            atomic_store(&radio_active, false);
            runtime_random_wifi_started(false);
        } /* Otherwise RF/SAR remains conservatively active. */
    }
    if (stopped == ESP_OK) {
        ap_running = false;
#if CONFIG_CAB_R1_WSS
        candidate_attempt = false;
#endif
    }
    esp_err_t error = event_fence();
    /* An already-running callback may have observed candidate_live before stop.
     * Fence waits for it, then invalidate again so RF-off never keeps a session. */
    invalidate();
    return stopped == ESP_OK ? error : stopped;
}

static esp_err_t radio_start(void)
{
    /* Serialize against temporary SAR BEFORE RF can start. During transition,
     * reseeds fail closed: RF is not qualified until start AND PS_NONE succeed. */
    runtime_random_wifi_transition_begin();
    esp_err_t error = esp_wifi_start();
    if (error != ESP_OK) {
        /* A partial start is not assumed RF-off. Confirm stop before rollback. */
        esp_err_t stopped = esp_wifi_stop();
        bool active = stopped != ESP_OK && stopped != ESP_ERR_WIFI_NOT_STARTED;
        atomic_store(&radio_active, active);
        if (!active) runtime_random_wifi_started(false);
        return error;
    }
    atomic_store(&radio_active, true);
    error = esp_wifi_set_ps(WIFI_PS_NONE);
    if (error == ESP_OK) runtime_random_wifi_started(true);
    /* PS failure keeps active=true AND entropy transition closed. */
    return error;
}

static esp_err_t configure_sta(const char *ssid, const char *password)
{
    size_t s = strlen(ssid), p = strlen(password);
    if (!s || s > 32 || (p && (p < 8 || p > 63))) return ESP_ERR_INVALID_ARG;
    wifi_config_t config = {0};
    memcpy(config.sta.ssid, ssid, s);
    memcpy(config.sta.password, password, p);
    config.sta.threshold.authmode = p ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    esp_err_t error = ESP_OK;
#if CONFIG_CAB_R1_WSS
    /* AP start configured APSTA already. Updating the inactive STA must never
     * switch to STA-only mode or change the AP's SSID, DHCP or socket bindings. */
    if (!ap_running)
#endif
        error = esp_wifi_set_mode(WIFI_MODE_STA);
    if (error == ESP_OK) error = esp_wifi_set_config(WIFI_IF_STA, &config);
    volatile unsigned char *wipe = (volatile unsigned char *)&config;
    for (size_t i = 0; i < sizeof config; ++i) wipe[i] = 0;
    return error;
}

static esp_err_t stored_station(void)
{
    char ssid[33] = {0}, password[65] = {0};
    size_t s = sizeof ssid, p = sizeof password;
    esp_err_t error = config_store_get_str("wifi_cfg", "ssid", ssid, &s);
    if (error == ESP_OK) error = config_store_get_str("wifi_cfg", "password", password, &p);
    if (error == ESP_OK) error = configure_sta(ssid, password);
    /* Credentials never leave RAM/driver RAM and are not logged. */
    volatile char *wipe = password;
    for (size_t i = 0; i < sizeof password; ++i) wipe[i] = 0;
    return error;
}

static esp_err_t ensure_reconnect(void)
{
    if (reconnect_created) return ESP_OK;
    if (xTaskCreate(reconnect_task, "wifi_reconnect", 3072, NULL, 3, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    reconnect_created = true;
    return ESP_OK;
}

esp_err_t wifi_link_start(void)
{
    /* Preserve the no-credential boot contract without starting the driver. */
    char check[33]; size_t size = sizeof check;
    esp_err_t error = config_store_get_str("wifi_cfg", "ssid", check, &size);
    if (error != ESP_OK) return error;
    if (atomic_load(&provisioning) || wifi_link_radio_active()) return ESP_ERR_INVALID_STATE;
    error = ensure_driver();
    if (error == ESP_OK) error = stored_station();
    if (error == ESP_OK) error = radio_start();
    if (error == ESP_OK) error = ensure_reconnect();
    if (error == ESP_OK) {
        atomic_store(&normal_enabled, true);
        xEventGroupSetBits(events, retry);
    }
    return error;
}

static bool owned(void)
{
    return setup_owner && setup_owner == xTaskGetCurrentTaskHandle();
}
esp_err_t wifi_link_provision_prepare(void)
{
    if (setup_owner && setup_owner != xTaskGetCurrentTaskHandle()) return ESP_ERR_INVALID_STATE;
    esp_err_t error = ensure_driver();
    if (error != ESP_OK) return error;
    xSemaphoreTake(connect_gate, portMAX_DELAY);
    if (!setup_owner) previous_http_ready = atomic_load(&http_ready);
    setup_owner = xTaskGetCurrentTaskHandle();
    validity_clear(1, 0);
    atomic_store(&normal_enabled, false);
    atomic_store(&http_ready, false);
    xEventGroupClearBits(events, retry);
    xSemaphoreGive(connect_gate);
    return radio_stop();
}

/* Reject invalid UTF-8, embedded controls and DEL so downstream HTTP JSON can
 * always encode this UTF-8 string. Quotes/backslashes still require JSON escaping. */
static bool safe_utf8(const unsigned char *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        unsigned c = s[i++], value, need;
        if (c < 0x80) { if (c < 0x20 || c == 0x7f) return false; continue; }
        if (c >= 0xc2 && c <= 0xdf) { value = c & 31; need = 1; }
        else if (c >= 0xe0 && c <= 0xef) { value = c & 15; need = 2; }
        else if (c >= 0xf0 && c <= 0xf4) { value = c & 7; need = 3; }
        else return false;
        if (i + need > n) return false;
        unsigned bytes = need;
        while (need--) { c = s[i++]; if ((c & 0xc0) != 0x80) return false; value = (value << 6) | (c & 63); }
        if ((bytes == 2 && value < 0x800) || (bytes == 3 && value < 0x10000) ||
            (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff) return false;
    }
    return true;
}

esp_err_t wifi_link_provision_scan(wifi_setup_network_t *out, size_t capacity, size_t *count)
{
    if (!owned()) return ESP_ERR_INVALID_STATE;
#if !CONFIG_CAB_R1_WSS
    if (ap_running) return ESP_ERR_INVALID_STATE;
#endif
    if (!count || (!out && capacity) || capacity > 64) return ESP_ERR_INVALID_ARG;
    *count = 0;
    /* Rescan on the existing APSTA radio; initial discovery uses STA alone. */
    esp_err_t error = ESP_OK;
#if CONFIG_CAB_R1_WSS
    if (ap_running) error = wifi_link_provision_candidate_end();
    else
#endif
    {
        error = radio_stop();
        if (error == ESP_OK) error = esp_wifi_set_mode(WIFI_MODE_STA);
        if (error == ESP_OK) error = radio_start();
    }
    /* Country CN restricts the 2.4 GHz channel set. Active dwell is bounded per
     * channel; no auto-connect occurs in provisioning mode, including STA_START. */
    wifi_scan_config_t scan = {0};
    scan.show_hidden = true;
    scan.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    scan.scan_time.active.min = 40;
    scan.scan_time.active.max = 120;
    xEventGroupClearBits(events, scan_done);
    if (error == ESP_OK) error = esp_wifi_scan_start(&scan, false);
    if (error == ESP_OK && !(xEventGroupWaitBits(events, scan_done, pdTRUE, pdFALSE,
                                               pdMS_TO_TICKS(5000)) & scan_done)) {
        (void)esp_wifi_scan_stop();
        error = ESP_ERR_TIMEOUT;
    }
    uint16_t available = 0;
    if (error == ESP_OK) error = esp_wifi_scan_get_ap_num(&available);
    /* One small fixed heap allocation, independent of caller capacity/AP count. */
    wifi_ap_record_t *records = NULL;
    if (error == ESP_OK && available && capacity) {
        uint16_t take = available < 64 ? available : 64;
        records = calloc(take, sizeof *records);
        if (!records) error = ESP_ERR_NO_MEM;
        else {
            error = esp_wifi_scan_get_ap_records(&take, records);
            if (error == ESP_OK) for (uint16_t i = 0; i < take && *count < capacity; ++i) {
                size_t n = strnlen((const char *)records[i].ssid, 32);
                if (!n || !safe_utf8(records[i].ssid, n)) continue;
                wifi_setup_network_t *dest = &out[(*count)++];
                memset(dest, 0, sizeof *dest);
                memcpy(dest->ssid, records[i].ssid, n);
                dest->rssi = records[i].rssi;
                dest->auth = (unsigned)records[i].authmode;
            }
        }
    }
    free(records);
    /* Release the SDK scan list even on allocation/get-record failure or cap=0. */
    esp_err_t cleared = esp_wifi_clear_ap_list();
    if (error == ESP_OK) error = cleared;
#if CONFIG_CAB_R1_WSS
    if (ap_running) return error;
#endif
    esp_err_t stopped = radio_stop();
    return error == ESP_OK ? stopped : error;
}

esp_err_t wifi_link_provision_ap_start(const char *ssid, const char *password)
{
    if (!owned() || ap_running) return ESP_ERR_INVALID_STATE;
    if (!ssid || !password) return ESP_ERR_INVALID_ARG;
    size_t s = strlen(ssid), p = strlen(password);
    if (s != 16 || strncmp(ssid, "ADH-Setup-", 10) || p < 16 || p > 63) return ESP_ERR_INVALID_ARG;
    for (size_t i = 10; i < s; ++i)
        if (!((ssid[i] >= '0' && ssid[i] <= '9') || (ssid[i] >= 'A' && ssid[i] <= 'F') ||
              (ssid[i] >= 'a' && ssid[i] <= 'f'))) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < p; ++i) if ((unsigned char)password[i] < 33 || (unsigned char)password[i] > 126) return ESP_ERR_INVALID_ARG;
    esp_err_t error = radio_stop();
    if (error != ESP_OK) return error;
    if (!ap_netif) ap_netif = esp_netif_create_default_wifi_ap();
    if (!ap_netif) return ESP_ERR_NO_MEM;
    error = esp_netif_dhcps_stop(ap_netif);
    if (error != ESP_OK && error != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) return error;
    esp_netif_ip_info_t info = {0};
    info.ip.addr = ESP_IP4TOADDR(192, 168, 4, 1);
    info.gw.addr = ESP_IP4TOADDR(192, 168, 4, 1);
    info.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
    error = esp_netif_set_ip_info(ap_netif, &info);
    if (error != ESP_OK) return error;
    wifi_config_t config = {0};
    memcpy(config.ap.ssid, ssid, s);
    config.ap.ssid_len = (uint8_t)s;
    memcpy(config.ap.password, password, p);
    config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    config.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
    config.ap.channel = 1;
    config.ap.max_connection = 1;
#if CONFIG_CAB_R1_WSS
    error = esp_wifi_set_mode(WIFI_MODE_APSTA);
#else
    error = esp_wifi_set_mode(WIFI_MODE_AP);
#endif
    if (error == ESP_OK) error = esp_wifi_set_config(WIFI_IF_AP, &config);
    volatile unsigned char *wipe = (volatile unsigned char *)&config;
    for (size_t i = 0; i < sizeof config; ++i) wipe[i] = 0;
    if (error == ESP_OK) error = radio_start();
    /* Default AP_START handler must bring the netif up before the caller binds
     * its portal sockets and before we assert DHCP server readiness. */
    if (error == ESP_OK) error = event_fence();
    if (error == ESP_OK) {
        error = esp_netif_dhcps_start(ap_netif);
        if (error == ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) error = ESP_OK;
    }
    if (error == ESP_OK) ap_running = true;
    else (void)radio_stop();
    return error;
}

esp_err_t wifi_link_provision_ap_stop(void)
{
    if (!owned()) return ESP_ERR_INVALID_STATE;
    return radio_stop();
}

#if CONFIG_CAB_R1_WSS
esp_err_t wifi_link_provision_ap_ifname(char *out, size_t capacity)
{
    if (!out || capacity < 8) return ESP_ERR_INVALID_ARG;
    if (!owned() || !ap_running || !ap_netif) return ESP_ERR_INVALID_STATE;
    return esp_netif_get_netif_impl_name(ap_netif, out);
}

esp_err_t wifi_link_provision_candidate_end(void)
{
    if (!owned() || !ap_running) return ESP_ERR_INVALID_STATE;
    validity_clear(-1, 0);
    if (!candidate_attempt) return ESP_OK;
    if (!atomic_load(&candidate_disconnected)) {
        esp_err_t error = esp_wifi_disconnect();
        if (error != ESP_OK && error != ESP_ERR_WIFI_NOT_CONNECT) return error;
        int64_t deadline = esp_timer_get_time() + 2000000;
        while (!atomic_load(&candidate_disconnected)) {
            int64_t remaining = deadline - esp_timer_get_time();
            if (remaining <= 0) return ESP_ERR_TIMEOUT;
            TickType_t ticks = pdMS_TO_TICKS((uint32_t)((remaining + 999) / 1000));
            xEventGroupWaitBits(events, setup_changed, pdTRUE, pdFALSE, ticks ? ticks : 1);
        }
    }
    /* Disconnect was observed. Drain any callback already handling IP or a
     * disconnect before rearming, including a repeat attempt on the same SSID. */
    esp_err_t error = event_fence();
    if (error == ESP_OK) candidate_attempt = false;
    return error;
}
#endif

esp_err_t wifi_link_provision_candidate(const char *ssid, const char *password,
                                       uint32_t timeout_ms, wifi_setup_result_t *result)
{
    if (!owned()) return ESP_ERR_INVALID_STATE;
#if CONFIG_CAB_R1_WSS
    if (!ap_running) return ESP_ERR_INVALID_STATE;
#else
    if (ap_running) return ESP_ERR_INVALID_STATE;
#endif
    if (!ssid || !password || !result || !timeout_ms || timeout_ms > 60000) return ESP_ERR_INVALID_ARG;
    memset(result, 0, sizeof *result);
    result->failure = WIFI_SETUP_DRIVER_ERROR;
#if CONFIG_CAB_R1_WSS
    esp_err_t error = wifi_link_provision_candidate_end();
#else
    esp_err_t error = radio_stop();
#endif
    if (error == ESP_OK) error = configure_sta(ssid, password);
    if (error != ESP_OK) return error;
    memcpy(candidate_ssid, ssid, strlen(ssid) + 1);
    wifi_link_session_lock();
    candidate_epoch = next_epoch();
    result->epoch = candidate_epoch;
    wifi_link_session_unlock();
    if (!result->epoch) return ESP_ERR_INVALID_STATE;
#if CONFIG_CAB_R1_WSS
    atomic_store(&candidate_disconnected, false);
#endif
    atomic_store(&candidate_associated, false);
    atomic_store(&candidate_dhcp, false);
    atomic_store(&candidate_failure, WIFI_SETUP_OK);
    xEventGroupClearBits(events, setup_changed);
    wifi_link_session_lock();
    atomic_store(&candidate_live, true);
    wifi_link_session_unlock();
#if CONFIG_CAB_R1_WSS
    error = esp_wifi_connect();
    candidate_attempt = error == ESP_OK;
#else
    error = radio_start();
    if (error == ESP_OK) error = esp_wifi_connect();
#endif
    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    while (error == ESP_OK && atomic_load(&candidate_live) && !atomic_load(&candidate_dhcp)) {
        int64_t remaining = deadline - esp_timer_get_time();
        if (remaining <= 0) break;
        TickType_t ticks = pdMS_TO_TICKS((uint32_t)((remaining + 999) / 1000));
        xEventGroupWaitBits(events, setup_changed, pdTRUE, pdFALSE, ticks ? ticks : 1);
    }
    result->associated = atomic_load(&candidate_associated);
    result->dhcp = atomic_load(&candidate_dhcp);
    result->failure = (wifi_setup_failure_t)atomic_load(&candidate_failure);
    if (error == ESP_OK && result->failure == WIFI_SETUP_OK && result->dhcp &&
        wifi_link_session() == candidate_epoch) return ESP_OK;
    if (error != ESP_OK) result->failure = WIFI_SETUP_DRIVER_ERROR;
    else if (result->failure == WIFI_SETUP_OK)
        result->failure = result->associated ? WIFI_SETUP_DHCP_TIMEOUT : WIFI_SETUP_ASSOC_TIMEOUT;
#if CONFIG_CAB_R1_WSS
    esp_err_t stopped = wifi_link_provision_candidate_end();
#else
    esp_err_t stopped = radio_stop();
#endif
    if (stopped != ESP_OK) { result->failure = WIFI_SETUP_DRIVER_ERROR; return stopped; }
    return error != ESP_OK ? error : ESP_ERR_TIMEOUT;
}

esp_err_t wifi_link_provision_restore(bool had_credentials)
{
    if (!owned()) return ESP_ERR_INVALID_STATE;
    esp_err_t error = radio_stop();
    if (error != ESP_OK) return error;
    if (ap_netif) {
        esp_netif_destroy_default_wifi(ap_netif);
        ap_netif = NULL;
    }
    if (had_credentials) {
        error = stored_station();
        if (error == ESP_OK) error = ensure_reconnect();
        /* Keep event isolation until start has completed and old events drained. */
        if (error == ESP_OK) error = radio_start();
        if (error == ESP_OK) error = event_fence();
        if (error != ESP_OK) { (void)radio_stop(); return error; }
    }
    xSemaphoreTake(connect_gate, portMAX_DELAY);
    atomic_store(&http_ready, previous_http_ready);
    atomic_store(&normal_enabled, had_credentials);
    validity_clear(0, 0);
    setup_owner = NULL;
    if (had_credentials) xEventGroupSetBits(events, retry);
    xSemaphoreGive(connect_gate);
    return ESP_OK;
}
