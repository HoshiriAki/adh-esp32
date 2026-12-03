#include "network_manager.h"
#include <stdatomic.h>
#include <stdio.h>
#include "event_journal.h"
#include "runtime_events.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "erp_https.h"
#include "wifi_link.h"

static _Atomic uint32_t generation = 1;
static atomic_int route;
static atomic_int state = NETWORK_INITIALIZING;
network_state_t network_manager_state(void) { return (network_state_t)atomic_load(&state); }
void network_manager_handshaking(void) { atomic_store(&state, NETWORK_SERVER_HANDSHAKE); }
void network_manager_confirm_wifi_recovery(void)
{
    if (wifi_link_session() && network_manager_transport() == NETWORK_CELLULAR) {
        network_manager_invalidate(); atomic_store(&route, NETWORK_WIFI); atomic_store(&state, NETWORK_WIFI_ONLINE);
    }
}
static atomic_bool online;
static uint32_t wifi_epoch;
static network_post_fn cell_post;
static bool (*cell_available)(void);
/* Worker-owned independent clocks: standalone retry must never be bypassed by
 * route fallback; cellular candidate probes must never disturb its live lease. */
#define WIFI_RECOVERY_INTERVAL_US INT64_C(60000000)
#define WIFI_RETRY_MAX_FAILURES 7u
static int64_t wifi_reconnect_at, wifi_probe_at;
static unsigned wifi_failures;
static void reset_wifi_backoff(void)
{
    wifi_failures = 0;
    wifi_reconnect_at = 0;
}
static void wifi_server_failed(void)
{
    if (wifi_failures < WIFI_RETRY_MAX_FAILURES) ++wifi_failures;
    int64_t delay = INT64_C(1000000) << (wifi_failures - 1);
    if (delay > WIFI_RECOVERY_INTERVAL_US) delay = WIFI_RECOVERY_INTERVAL_US;
    wifi_reconnect_at = esp_timer_get_time() + delay;
    wifi_probe_at = esp_timer_get_time() + WIFI_RECOVERY_INTERVAL_US;
}
bool network_manager_wifi_recovery_due(void)
{
    return network_manager_transport() == NETWORK_CELLULAR && wifi_link_session() && esp_timer_get_time() >= wifi_probe_at;
}
void network_manager_defer_wifi_recovery(void)
{
    wifi_probe_at = esp_timer_get_time() + WIFI_RECOVERY_INTERVAL_US;
    atomic_store(&state, atomic_load(&online) ? NETWORK_SERVER_READY : NETWORK_CELLULAR_ONLINE);
}
static _Atomic uint32_t authenticated_epoch;
void network_manager_set_cell_transport(network_post_fn post, bool (*available)(void))
{
    network_manager_invalidate(); cell_post = post; cell_available = available;
}

void network_manager_invalidate(void)
{
    atomic_store(&online, false);
    atomic_store(&state, NETWORK_RECOVERING);
    /* Never wrap into an old valid lease: after UINT32_MAX lock out until reboot. */
    uint32_t old = atomic_load(&generation);
    while (old && !atomic_compare_exchange_weak(&generation, &old, old == UINT32_MAX ? 0 : old + 1)) {}
}
uint32_t network_manager_generation(void) { return atomic_load(&generation); }
bool network_manager_is_current(uint32_t epoch)
{
    if (!epoch || epoch != network_manager_generation()) return false;
    network_transport_t active_route = network_manager_transport();
    if (active_route == NETWORK_WIFI) { uint32_t wifi = wifi_link_session(); return wifi && wifi == wifi_epoch; }
    return active_route == NETWORK_CELLULAR && cell_available && cell_available();
}
network_transport_t network_manager_transport(void) { return (network_transport_t)atomic_load(&route); }
void network_manager_refresh(void)
{
    uint32_t wifi = wifi_link_session();
    bool cell = cell_post && cell_available && cell_available();
    /* A replaced/lost WiFi epoch cannot inherit an old link's failure count.
     * This does NOT expedite a probe or invalidate a working cellular session. */
    if (wifi_epoch != wifi) reset_wifi_backoff();
    network_transport_t current = network_manager_transport();
    network_transport_t next = current == NETWORK_CELLULAR && cell ? NETWORK_CELLULAR :
        wifi && esp_timer_get_time() >= wifi_reconnect_at ? NETWORK_WIFI :
        cell ? NETWORK_CELLULAR : NETWORK_NONE;
    if (next == NETWORK_CELLULAR && current != NETWORK_CELLULAR)
        wifi_probe_at = esp_timer_get_time() + WIFI_RECOVERY_INTERVAL_US;
    if (current == NETWORK_CELLULAR && cell && wifi && esp_timer_get_time() >= wifi_probe_at)
        atomic_store(&state, NETWORK_RECOVERING); /* candidate only; never drop working cell */
    if (!wifi && next == NETWORK_NONE) atomic_store(&state, cell_post ? NETWORK_CELLULAR_CONNECTING : NETWORK_UNAVAILABLE);
    if ((next == NETWORK_WIFI && wifi_epoch != wifi) || next != network_manager_transport()) {
        network_manager_invalidate();
        wifi_epoch = wifi;
        atomic_store(&state, next == NETWORK_WIFI ? NETWORK_WIFI_CONNECTING : next == NETWORK_CELLULAR ? NETWORK_CELLULAR_CONNECTING : NETWORK_UNAVAILABLE);
        atomic_store(&route, next);
        atomic_store(&state, next == NETWORK_WIFI ? NETWORK_WIFI_ONLINE : next == NETWORK_CELLULAR ? NETWORK_CELLULAR_ONLINE : NETWORK_UNAVAILABLE);
        char body[96];
        int n = snprintf(body, sizeof body, "{\"candidate\":%u,\"generation\":%lu,\"serverOnline\":false}", next, (unsigned long)network_manager_generation());
        esp_err_t event_error = event_journal_submit(RUNTIME_EVENT_NETWORK, body, (size_t)n, esp_timer_get_time()/1000);
        if (event_error != ESP_OK) ESP_LOGW("network", "event staging failed: %d", event_error);
    }
    wifi_epoch = wifi;
}
void network_manager_server_result(uint32_t epoch, bool authenticated)
{
    if (!network_manager_is_current(epoch)) return;
    if (!authenticated) {
        if (network_manager_transport() == NETWORK_WIFI) wifi_server_failed();
        network_manager_invalidate(); network_manager_refresh(); return;
    }
    if (network_manager_transport() == NETWORK_WIFI) reset_wifi_backoff();
    atomic_store(&authenticated_epoch, epoch); atomic_store(&online, true); atomic_store(&state, NETWORK_SERVER_READY);
}
bool network_manager_server_online(void) { return atomic_load(&online) && network_manager_is_current(atomic_load(&authenticated_epoch)); }
esp_err_t network_manager_post(const char *url, const char *json, const char *auth,
                               char *response, size_t capacity, int *status)
{
    if (!url || !json || !response || !capacity || !status) return ESP_ERR_INVALID_ARG;
    *status = 0; response[0] = 0;
    network_manager_refresh();
    uint32_t epoch = network_manager_generation();
    if (!network_manager_is_current(epoch)) return ESP_ERR_INVALID_STATE;
    network_transport_t used = network_manager_transport();
    network_post_fn send = used == NETWORK_WIFI ? https_post : cell_post;
    if (!send) return ESP_ERR_NOT_SUPPORTED;
    esp_err_t err = send(url, json, auth, response, capacity, status);
    network_manager_refresh();
    if (!network_manager_is_current(epoch)) return ESP_ERR_INVALID_STATE;
    if (err != ESP_OK || *status == 401 || *status == 403 || *status >= 500) {
        if (used == NETWORK_WIFI) wifi_server_failed();
        network_manager_invalidate();
        network_manager_refresh();
        return err != ESP_OK ? err : ESP_ERR_INVALID_RESPONSE;
    }
    return err;
}
