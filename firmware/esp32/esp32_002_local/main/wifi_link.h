#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct wifi_setup_network_t {
    char ssid[33];
    int rssi;
    unsigned auth;
} wifi_setup_network_t;
typedef enum wifi_setup_failure_t {
    WIFI_SETUP_OK, WIFI_SETUP_AUTH_FAILED, WIFI_SETUP_NO_AP,
    WIFI_SETUP_ASSOC_TIMEOUT, WIFI_SETUP_DHCP_TIMEOUT, WIFI_SETUP_DRIVER_ERROR
} wifi_setup_failure_t;
typedef struct wifi_setup_result_t {
    wifi_setup_failure_t failure;
    uint32_t epoch;
    bool associated, dhcp;
} wifi_setup_result_t;
/* All provisioning APIs are serialized by one owner task, after ERP quiesce and
 * maintenance acquisition. Stop portal HTTP/DNS before ap_stop. No NVS writes.
 * scan returns only valid UTF-8 SSIDs (invalid/control SSIDs are omitted); scan
 * metadata is discovery only, never authentication. Hidden SSIDs may be manual.
 * candidate success preserves its session for the separate server probe.
 * timeout_ms is 1..60000; failures invalidate that session. scan capacity is
 * 0..64; scan has a 5s deadline (plus bounded stop/fence cleanup). prepare may
 * be retried by the same owner after error; restore releases that ownership.
 * AP SSID must be ADH-Setup- plus six hex digits; caller supplies a fresh DRBG
 * password of 16..63 visible non-space ASCII characters per setup window. */
esp_err_t wifi_link_provision_prepare(void);
esp_err_t wifi_link_provision_scan(wifi_setup_network_t *out, size_t capacity, size_t *count);
esp_err_t wifi_link_provision_ap_start(const char *ssid, const char *password);
esp_err_t wifi_link_provision_ap_stop(void);
esp_err_t wifi_link_provision_candidate(const char *ssid, const char *password,
                                       uint32_t timeout_ms, wifi_setup_result_t *result);
esp_err_t wifi_link_provision_restore(bool had_credentials);
#if CONFIG_CAB_R1_WSS
/* During R1 setup APSTA stays active. End invalidates/disconnects only the
 * temporary STA and drains its events; an unconfirmed stop inhibits new STA
 * attempts, but does not close the AP. Resolve the AP netif before portal bind. */
esp_err_t wifi_link_provision_candidate_end(void);
esp_err_t wifi_link_provision_ap_ifname(char *out, size_t capacity);
#endif

#if CONFIG_CAB_ETHERNET_W5500 || CONFIG_CAB_R1_WSS
#include "esp_netif.h"
/* Interface binding is independent of the active Network Manager route. */
esp_netif_t *wifi_link_netif(void);
esp_err_t wifi_link_get_ifname(char *out, size_t capacity);
esp_err_t wifi_link_make_default(void);
#endif
esp_err_t wifi_link_start(void);
bool wifi_link_get_ip(char *out, size_t size);
bool wifi_link_has_ip(void);
/* Physical STA epoch; R1 bound transports may use a temporary setup epoch. */
uint32_t wifi_link_session(void);
/* Task-context short boundary shared with Manager promotion. No SDK, callbacks,
 * event groups or logs while held. session_locked requires this lock and returns
 * no network-selectable Wi-Fi epoch during R1 setup, even if STA has IP. */
void wifi_link_session_lock(void);
void wifi_link_session_unlock(void);
uint32_t wifi_link_session_locked(void);
void wifi_link_publish_http(void);
bool wifi_link_rssi(int *rssi);
/* True after RF start even when disconnected, or when partial-start cleanup
 * could not prove RF off. PS_NONE failure never disguises an active radio. */
bool wifi_link_radio_active(void);
