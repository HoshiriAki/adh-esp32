#include "network_manager.h"
#include <stdatomic.h>
#include <stdio.h>
#include "event_journal.h"
#include "runtime_events.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "erp_https.h"
#include "wifi_link.h"
#if CONFIG_CAB_ETHERNET_W5500
#include "ethernet_link.h"
#define ethernet_epoch_now ethernet_link_session
#else
static uint32_t ethernet_epoch_now(void) { return 0; }
#endif

static uint32_t ethernet_seen, ethernet_epoch;
static unsigned ethernet_failures;
static int64_t ethernet_retry_at;
static void ethernet_failed(void)
{
    if (ethernet_failures < 7) ++ethernet_failures;
    int64_t delay = INT64_C(1000000) << (ethernet_failures - 1);
    if (delay > INT64_C(60000000)) delay = INT64_C(60000000);
    ethernet_retry_at = esp_timer_get_time() + delay;
}
static bool native_default(network_transport_t selected)
{
#if CONFIG_CAB_ETHERNET_W5500
    if (selected == NETWORK_ETHERNET) return ethernet_link_make_default() == ESP_OK;
    if (selected == NETWORK_WIFI) return wifi_link_make_default() == ESP_OK;
#else
    (void)selected;
#endif
    return true;
}

static _Atomic uint32_t generation = 1;
static atomic_int route;
static atomic_int state = NETWORK_INITIALIZING;
network_state_t network_manager_state(void) { return (network_state_t)atomic_load(&state); }
void network_manager_handshaking(void) { atomic_store(&state, NETWORK_SERVER_HANDSHAKE); }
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
    atomic_store(&state, network_manager_server_online() ? NETWORK_SERVER_READY : NETWORK_CELLULAR_ONLINE);
}
static _Atomic uint32_t authenticated_epoch;
void network_manager_set_cell_transport(network_post_fn post, bool (*available)(void))
{
    network_manager_invalidate(); cell_post = post; cell_available = available;
}

static void invalidate_local(void)
{
    atomic_store(&authenticated_epoch, 0);
    atomic_store(&state, NETWORK_RECOVERING);
    /* Never wrap into an old valid lease: after UINT32_MAX lock out until reboot. */
    uint32_t old = atomic_load(&generation);
    while (old && !atomic_compare_exchange_weak(&generation, &old, old == UINT32_MAX ? 0 : old + 1)) {}
}
void network_manager_invalidate(void)
{
    wifi_link_session_lock();
    invalidate_local();
    wifi_link_session_unlock();
}
void network_manager_wifi_changed_locked(void)
{
    network_transport_t current = (network_transport_t)atomic_load(&route);
    if (current != NETWORK_CELLULAR && current != NETWORK_ETHERNET)
        invalidate_local(); /* local atomics only; caller already holds mux */
}
void network_manager_cellular_lost(void)
{
    wifi_link_session_lock();
    if (network_manager_transport() == NETWORK_CELLULAR) invalidate_local();
    wifi_link_session_unlock();
}

static bool wifi_epoch_current_locked(void)
{
    return wifi_epoch && wifi_link_session_locked() == wifi_epoch;
}

uint32_t network_manager_generation(void) { return atomic_load(&generation); }
bool network_manager_is_current(uint32_t epoch)
{
    if (!epoch) return false;
    wifi_link_session_lock();
    network_transport_t active_route = network_manager_transport();
    bool current = epoch == network_manager_generation();
    if (current && active_route == NETWORK_WIFI) current = wifi_epoch_current_locked();
    if (current && active_route == NETWORK_ETHERNET)
        current = ethernet_epoch && ethernet_epoch == ethernet_epoch_now();
    wifi_link_session_unlock();
    if (active_route == NETWORK_CELLULAR)
        return current && cell_available && cell_available() && epoch == network_manager_generation();
    return current && active_route != NETWORK_NONE;
}
network_transport_t network_manager_transport(void) { return (network_transport_t)atomic_load(&route); }
static void route_event(network_transport_t next, uint32_t committed_generation)
{
    char body[96];
    int n = snprintf(body, sizeof body, "{\"candidate\":%u,\"generation\":%lu,\"serverOnline\":false}", next, (unsigned long)committed_generation);
    esp_err_t e = event_journal_submit(RUNTIME_EVENT_NETWORK, body, (size_t)n, esp_timer_get_time()/1000);
    if (e != ESP_OK) ESP_LOGW("network", "event staging failed: %d", e);
}
bool network_manager_ethernet_recovery_due(void)
{
    return network_manager_transport() != NETWORK_ETHERNET && ethernet_epoch_now() &&
        esp_timer_get_time() >= ethernet_retry_at && network_manager_server_online();
}
void network_manager_defer_ethernet_recovery(void)
{
    ethernet_failed(); /* Does not revoke the active lower-priority lease. */
}
bool network_manager_confirm_ethernet_recovery(uint32_t base, uint32_t link_epoch)
{
#if CONFIG_CAB_ETHERNET_W5500
    network_transport_t active_route = network_manager_transport();
    if (!base || base == UINT32_MAX || (active_route != NETWORK_WIFI && active_route != NETWORK_CELLULAR) ||
        !network_manager_is_current(base) || !link_epoch || link_epoch != ethernet_epoch_now()) return false;
    /* Cellular is not a native netif: save the actual default, not route enum.
     * Native IDF cannot restore NULL, so do not start a swap without a target. */
    esp_netif_t *previous = esp_netif_get_default_netif();
    if (!previous || !native_default(NETWORK_ETHERNET)) return false;
    bool cell_ready = active_route == NETWORK_CELLULAR && cell_available && cell_available();

    /* The worker owns promotion. Wi-Fi/Cellular invalidation shares this mux;
     * the Ethernet driver holds only its own state lock in link/IP callbacks.
     * Keep that lock through publication so its epoch cannot change after validation. */
    bool committed = false;
    const uint32_t next = base + 1;
    wifi_link_session_lock();
    if (network_manager_transport() == active_route &&
        (active_route == NETWORK_WIFI ? wifi_epoch_current_locked() : cell_ready)) {
        ethernet_link_session_lock();
        uint32_t expected = base;
        if (link_epoch == ethernet_link_session_locked() &&
            atomic_compare_exchange_strong(&generation, &expected, next)) {
            atomic_store(&authenticated_epoch, 0);
            ethernet_epoch = link_epoch;
            atomic_store(&route, NETWORK_ETHERNET);
            atomic_store(&state, NETWORK_ETHERNET_ONLINE);
            ethernet_failures = 0;
            ethernet_retry_at = 0;
            committed = true;
        }
        ethernet_link_session_unlock();
    }
    wifi_link_session_unlock();

    if (!committed) {
        esp_err_t error = esp_netif_set_default_netif(previous);
        if (error != ESP_OK) ESP_LOGW("network", "default restore failed: %d", error);
        return false;
    }
    route_event(NETWORK_ETHERNET, next);
    return true;
#else
    (void)base; (void)link_epoch;
    return false;
#endif
}
bool network_manager_confirm_wifi_recovery(uint32_t base, uint32_t link_epoch)
{
    if (!base || base == UINT32_MAX || network_manager_transport() != NETWORK_CELLULAR ||
        !network_manager_is_current(base) || !link_epoch || link_epoch != wifi_link_session()) return false;
#if CONFIG_CAB_ETHERNET_W5500
    /* Cellular has no native netif; its previous native default may still be
     * Ethernet. Never infer the rollback pointer from the active route enum. */
    esp_netif_t *previous = esp_netif_get_default_netif();
    if (!previous) return false;
    bool selected = native_default(NETWORK_WIFI);
#endif
    /* Availability can execute external work (Cell modem callback). Snapshot it
     * outside the mux, then validate only local epoch/generation/route inside. */
    bool available = cell_available && cell_available();
    wifi_link_session_lock();
    uint32_t expected = base;
    bool committed =
#if CONFIG_CAB_ETHERNET_W5500
        selected &&
#endif
        available && link_epoch == wifi_link_session_locked() &&
        atomic_load(&route) == NETWORK_CELLULAR &&
        atomic_compare_exchange_strong(&generation, &expected, base + 1);
    if (committed) {
        atomic_store(&authenticated_epoch, 0);
        wifi_epoch = link_epoch;
        atomic_store(&route, NETWORK_WIFI);
        atomic_store(&state, NETWORK_WIFI_ONLINE);
    }
    wifi_link_session_unlock();
    if (!committed) {
#if CONFIG_CAB_ETHERNET_W5500
        esp_err_t error = esp_netif_set_default_netif(previous);
        /* Failure is not native restoration. The rejected WiFi candidate never
         * gains authorization; a valid Cell lease (UART, not native) survives. */
        if (error != ESP_OK) ESP_LOGW("network", "default restore failed: %d", error);
#endif
        return false;
    }
    return true;
}
void network_manager_refresh(void)
{
    uint32_t wifi = wifi_link_session(), eth = ethernet_epoch_now();
    bool cell = cell_post && cell_available && cell_available();
    /* Existing WiFi retry and cellular recovery clocks remain independent. */
    if (wifi_epoch != wifi) reset_wifi_backoff();
    if (ethernet_seen != eth) { ethernet_seen = eth; ethernet_failures = 0; ethernet_retry_at = 0; }
    network_transport_t current = network_manager_transport();
    network_transport_t lower = current == NETWORK_CELLULAR && cell ? NETWORK_CELLULAR :
        wifi && esp_timer_get_time() >= wifi_reconnect_at ? NETWORK_WIFI :
        cell ? NETWORK_CELLULAR : NETWORK_NONE;
    bool eth_eligible = eth && esp_timer_get_time() >= ethernet_retry_at;
    /* New IP alone cannot preempt an authenticated lower route. Session owns
     * the separate two-ACK candidate and commits it through confirm above. */
    network_transport_t next = eth_eligible && (current == NETWORK_ETHERNET || !network_manager_server_online()) ? NETWORK_ETHERNET : lower;
    bool changed = next != current || (next == NETWORK_WIFI && wifi_epoch != wifi) ||
        (next == NETWORK_ETHERNET && ethernet_epoch != eth);
    if (changed && next == NETWORK_ETHERNET && !native_default(next)) { ethernet_failed(); next = lower; }
    if (changed && next == NETWORK_WIFI && !native_default(next)) next = cell ? NETWORK_CELLULAR : NETWORK_NONE;
    if (next == NETWORK_CELLULAR && current != NETWORK_CELLULAR)
        wifi_probe_at = esp_timer_get_time() + WIFI_RECOVERY_INTERVAL_US;
    if (current == NETWORK_CELLULAR && cell && wifi && esp_timer_get_time() >= wifi_probe_at)
        atomic_store(&state, NETWORK_RECOVERING);
    if (!wifi && next == NETWORK_NONE) atomic_store(&state, cell_post ? NETWORK_CELLULAR_CONNECTING : NETWORK_UNAVAILABLE);
    bool replace = (next == NETWORK_WIFI && wifi_epoch != wifi) ||
        (next == NETWORK_ETHERNET && ethernet_epoch != eth) || next != current;
    uint32_t committed_generation = 0;
    wifi_link_session_lock();
    wifi_epoch = wifi;
    if (replace) {
        invalidate_local();
        ethernet_epoch = eth;
        atomic_store(&route, next);
        atomic_store(&state, next == NETWORK_ETHERNET ? NETWORK_ETHERNET_ONLINE :
            next == NETWORK_WIFI ? NETWORK_WIFI_ONLINE : next == NETWORK_CELLULAR ? NETWORK_CELLULAR_ONLINE : NETWORK_UNAVAILABLE);
        committed_generation = network_manager_generation();
    }
    wifi_link_session_unlock();
    if (replace) route_event(next, committed_generation);
}
void network_manager_server_result(uint32_t epoch, bool authenticated)
{
    if (!network_manager_is_current(epoch)) return;
    if (!authenticated) {
        if (network_manager_transport() == NETWORK_WIFI) wifi_server_failed();
        if (network_manager_transport() == NETWORK_ETHERNET) ethernet_failed();
        network_manager_invalidate(); network_manager_refresh(); return;
    }
    if (network_manager_transport() == NETWORK_WIFI) reset_wifi_backoff();
    atomic_store(&authenticated_epoch, epoch); atomic_store(&state, NETWORK_SERVER_READY);
}
bool network_manager_server_online(void) { return network_manager_is_current(atomic_load(&authenticated_epoch)); }
esp_err_t network_manager_post(const char *url, const char *json, const char *auth,
                               char *response, size_t capacity, int *status)
{
    if (!url || !json || !response || !capacity || !status) return ESP_ERR_INVALID_ARG;
    *status = 0; response[0] = 0;
    network_manager_refresh();
    uint32_t epoch = network_manager_generation();
    if (!network_manager_is_current(epoch)) return ESP_ERR_INVALID_STATE;
    network_transport_t used = network_manager_transport();
    network_post_fn send = used == NETWORK_CELLULAR ? cell_post : https_post;
    if (!send) return ESP_ERR_NOT_SUPPORTED;
    esp_err_t err = send(url, json, auth, response, capacity, status);
    network_manager_refresh();
    if (!network_manager_is_current(epoch)) return ESP_ERR_INVALID_STATE;
    if (err != ESP_OK || *status == 401 || *status == 403 || *status >= 500) {
        if (used == NETWORK_WIFI) wifi_server_failed();
        if (used == NETWORK_ETHERNET) ethernet_failed();
        network_manager_invalidate();
        network_manager_refresh();
        return err != ESP_OK ? err : ESP_ERR_INVALID_RESPONSE;
    }
    return err;
}
