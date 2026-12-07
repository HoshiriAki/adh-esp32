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
#define ethernet_link_session_locked ethernet_epoch_now
static void ethernet_link_session_lock(void) {}
static void ethernet_link_session_unlock(void) {}
#endif

/* The field profile may still create a Wi-Fi STA for manual provisioning.
 * Its link must never become an ERP route or displace a live cellular session. */
static uint32_t runtime_wifi_epoch_locked(void)
{
#if CONFIG_CAB_ETHERNET_CELLULAR_ONLY
    return 0;
#else
    return wifi_link_session_locked();
#endif
}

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
static bool native_route(network_transport_t selected)
{
    return selected == NETWORK_WIFI || selected == NETWORK_ETHERNET;
}

#if CONFIG_CAB_ETHERNET_W5500
static bool native_default(network_transport_t selected)
{
    if (selected == NETWORK_ETHERNET) return ethernet_link_make_default() == ESP_OK;
    return wifi_link_make_default() == ESP_OK;
}
#endif

static _Atomic uint32_t generation = 1;
static atomic_int route;
static atomic_int state = NETWORK_INITIALIZING;
static uint32_t wifi_epoch;
static network_post_fn cell_post;
/* Lease and selected revision belong to the Manager session mux. A renewal
 * keeps the same revision only while the existing lease is still live. */
#define CELL_LEASE_US INT64_C(45000000)
static uint64_t cell_revision, selected_cell_revision;
static int64_t cell_expires_at;
static bool native_default_unconfirmed;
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
static _Atomic uint32_t authenticated_epoch;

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
void network_manager_set_cell_transport(network_post_fn post)
{
    wifi_link_session_lock();
    invalidate_local();
    cell_post = post;
    wifi_link_session_unlock();
}

static void cell_lost_locked(void)
{
    cell_expires_at = 0;
    ++cell_revision;
    if (network_manager_transport() == NETWORK_CELLULAR) invalidate_local();
}

/* ESP32-S3's esp_timer_get_time is a lock-free, ISR-safe counter read. Sample
 * it after taking the mux so a blocked waiter cannot commit an expired lease. */
static void expire_cell_locked(int64_t now)
{
    if (cell_expires_at && now >= cell_expires_at) cell_lost_locked();
}

network_state_t network_manager_state(void)
{
    wifi_link_session_lock();
    expire_cell_locked(esp_timer_get_time());
    network_state_t current = (network_state_t)atomic_load(&state);
    wifi_link_session_unlock();
    return current;
}

void network_manager_publish_cellular(bool ready)
{
    wifi_link_session_lock();
    int64_t now = esp_timer_get_time();
    expire_cell_locked(now);
    if (ready) {
        if (!cell_expires_at) ++cell_revision;
        cell_expires_at = now + CELL_LEASE_US;
    } else if (cell_expires_at) cell_lost_locked();
    wifi_link_session_unlock();
}

bool network_manager_cellular_available(void)
{
    wifi_link_session_lock();
    expire_cell_locked(esp_timer_get_time());
    bool ready = cell_expires_at != 0;
    wifi_link_session_unlock();
    return ready;
}

uint64_t network_manager_cellular_epoch(void)
{
    wifi_link_session_lock();
    expire_cell_locked(esp_timer_get_time());
    const uint64_t epoch = cell_expires_at ? cell_revision : 0;
    wifi_link_session_unlock();
    return epoch;
}

/* Lock order is Wi-Fi session then Ethernet state. The driver callbacks take
 * only Ethernet state, so physical epoch reads can stay pinned through commit. */
static void lock_routes(void)
{
    wifi_link_session_lock();
    ethernet_link_session_lock();
}

static void unlock_routes(void)
{
    ethernet_link_session_unlock();
    wifi_link_session_unlock();
}

static bool current_locked(uint32_t epoch)
{
    if (!epoch || epoch != network_manager_generation()) return false;
    network_transport_t active = network_manager_transport();
    if (active == NETWORK_CELLULAR)
        return cell_post && cell_expires_at && selected_cell_revision == cell_revision;
    if (native_default_unconfirmed) return false;
    if (active == NETWORK_WIFI) return wifi_epoch && runtime_wifi_epoch_locked() == wifi_epoch;
    return active == NETWORK_ETHERNET && ethernet_epoch && ethernet_epoch == ethernet_link_session_locked();
}

uint32_t network_manager_generation(void) { return atomic_load(&generation); }
bool network_manager_is_current(uint32_t epoch)
{
    lock_routes();
    expire_cell_locked(esp_timer_get_time());
    bool current = current_locked(epoch);
    unlock_routes();
    return current;
}

bool network_manager_handshaking(uint32_t epoch)
{
    lock_routes();
    expire_cell_locked(esp_timer_get_time());
    bool current = current_locked(epoch);
    if (current) atomic_store(&state, NETWORK_SERVER_HANDSHAKE);
    unlock_routes();
    return current;
}

bool network_manager_wifi_recovery_due(void)
{
    wifi_link_session_lock();
    int64_t now = esp_timer_get_time();
    expire_cell_locked(now);
    bool due = network_manager_transport() == NETWORK_CELLULAR &&
        current_locked(network_manager_generation()) && runtime_wifi_epoch_locked() && now >= wifi_probe_at;
    wifi_link_session_unlock();
    return due;
}

void network_manager_defer_wifi_recovery(void)
{
    wifi_link_session_lock();
    int64_t now = esp_timer_get_time();
    expire_cell_locked(now);
    wifi_probe_at = now + WIFI_RECOVERY_INTERVAL_US;
    uint32_t epoch = network_manager_generation();
    if (network_manager_transport() == NETWORK_CELLULAR && current_locked(epoch))
        atomic_store(&state, atomic_load(&authenticated_epoch) == epoch ? NETWORK_SERVER_READY : NETWORK_CELLULAR_ONLINE);
    wifi_link_session_unlock();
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
#if CONFIG_CAB_ETHERNET_W5500
static void native_restore(esp_netif_t *previous)
{
    /* IDF 5.5.6 accepts only a valid netif. In particular, NULL cannot undo
     * an initial selection. Avoid a redundant setter when already restored. */
    esp_netif_t *actual = esp_netif_get_default_netif();
    if (actual == previous) return;
    esp_err_t error = previous ? esp_netif_set_default_netif(previous) : ESP_ERR_INVALID_STATE;
    actual = esp_netif_get_default_netif();
    if (error == ESP_OK && actual == previous) return;

    wifi_link_session_lock();
    native_default_unconfirmed = true;
    if (native_route(network_manager_transport())) invalidate_local();
    wifi_link_session_unlock();
    ESP_LOGW("network", "default restore failed: %d (wanted %p, actual %p)", error,
             (void *)previous, (void *)actual);
}

static bool select_native(network_transport_t next, esp_netif_t **previous)
{
    *previous = esp_netif_get_default_netif();
    if (native_default(next)) return true;
    /* A real IDF error has no post-mutation path. Restore only if the observed
     * pointer actually changed, including adapters that return after a swap. */
    native_restore(*previous);
    return false;
}
#endif

bool network_manager_confirm_ethernet_recovery(uint32_t base, uint32_t link_epoch,
                                               network_ethernet_promotion_t *promotion)
{
#if CONFIG_CAB_ETHERNET_W5500
    network_transport_t active = network_manager_transport();
    if (!base || base == UINT32_MAX || (active != NETWORK_WIFI && active != NETWORK_CELLULAR) ||
        !network_manager_is_current(base) || !link_epoch || link_epoch != ethernet_epoch_now()) return false;

    esp_netif_t *previous = esp_netif_get_default_netif();
    if (!previous) return false;
    if (!native_default(NETWORK_ETHERNET)) {
        native_restore(previous);
        return false;
    }

    const uint32_t next = base + 1;
    uint32_t expected = base;
    lock_routes();
    expire_cell_locked(esp_timer_get_time());
    bool committed = network_manager_transport() == active && current_locked(base) &&
        link_epoch == ethernet_link_session_locked() &&
        atomic_compare_exchange_strong(&generation, &expected, next);
    if (committed) {
        atomic_store(&authenticated_epoch, 0);
        ethernet_epoch = link_epoch;
        native_default_unconfirmed = false;
        atomic_store(&route, NETWORK_ETHERNET);
        atomic_store(&state, NETWORK_ETHERNET_ONLINE);
        ethernet_failures = 0;
        ethernet_retry_at = 0;
    }
    unlock_routes();
    if (!committed) {
        native_restore(previous);
        return false;
    }
    promotion->previous_default = previous;
    route_event(NETWORK_ETHERNET, next);
    return true;
#else
    (void)base; (void)link_epoch; (void)promotion;
    return false;
#endif
}

void network_manager_reject_ethernet_recovery(network_ethernet_promotion_t promotion)
{
#if CONFIG_CAB_ETHERNET_W5500
    /* The same worker owns selection and adoption. Once it rejects adoption,
     * the logical Ethernet route must stay unavailable until refreshed. */
    wifi_link_session_lock();
    native_default_unconfirmed = true;
    atomic_store(&authenticated_epoch, 0);
    atomic_store(&state, NETWORK_RECOVERING);
    wifi_link_session_unlock();
    native_restore(promotion.previous_default);
#else
    (void)promotion;
#endif
}

bool network_manager_confirm_wifi_recovery(uint32_t base, uint32_t link_epoch)
{
#if CONFIG_CAB_ETHERNET_CELLULAR_ONLY
    return false;
#endif
    if (!base || base == UINT32_MAX || network_manager_transport() != NETWORK_CELLULAR ||
        !network_manager_is_current(base) || !link_epoch || link_epoch != wifi_link_session()) return false;
#if CONFIG_CAB_ETHERNET_W5500
    esp_netif_t *previous = esp_netif_get_default_netif();
    if (!previous) return false;
    if (!native_default(NETWORK_WIFI)) {
        native_restore(previous);
        return false;
    }
#endif
    wifi_link_session_lock();
    expire_cell_locked(esp_timer_get_time());
    uint32_t expected = base;
    bool committed = network_manager_transport() == NETWORK_CELLULAR && current_locked(base) &&
        link_epoch == runtime_wifi_epoch_locked() &&
        atomic_compare_exchange_strong(&generation, &expected, base + 1);
    if (committed) {
        atomic_store(&authenticated_epoch, 0);
        wifi_epoch = link_epoch;
        native_default_unconfirmed = false;
        atomic_store(&route, NETWORK_WIFI);
        atomic_store(&state, NETWORK_WIFI_ONLINE);
    }
    wifi_link_session_unlock();
#if CONFIG_CAB_ETHERNET_W5500
    if (!committed) native_restore(previous);
#endif
    return committed;
}

static bool route_changes(network_transport_t current, network_transport_t next, uint32_t wifi, uint32_t eth)
{
    return next != current ||
        (next == NETWORK_WIFI && wifi_epoch != wifi) ||
        (next == NETWORK_ETHERNET && ethernet_epoch != eth) ||
        (next == NETWORK_CELLULAR && selected_cell_revision != cell_revision) ||
        (native_route(next) && native_default_unconfirmed);
}

void network_manager_refresh(void)
{
    lock_routes();
    int64_t now = esp_timer_get_time();
    expire_cell_locked(now);
    uint32_t wifi = runtime_wifi_epoch_locked(), eth = ethernet_link_session_locked();
    uint32_t base = network_manager_generation();
    uint64_t revision = cell_revision;
    bool cell = cell_post && cell_expires_at;
    network_transport_t current = network_manager_transport();

    /* Existing Wi-Fi retry and Cellular probe clocks remain independent. */
    if (wifi_epoch != wifi) reset_wifi_backoff();
    if (ethernet_seen != eth) { ethernet_seen = eth; ethernet_failures = 0; ethernet_retry_at = 0; }
    network_transport_t lower = current == NETWORK_CELLULAR && cell ? NETWORK_CELLULAR :
        wifi && now >= wifi_reconnect_at ? NETWORK_WIFI : cell ? NETWORK_CELLULAR : NETWORK_NONE;
    bool eth_eligible = eth && now >= ethernet_retry_at;
    bool online = current_locked(base) && atomic_load(&authenticated_epoch) == base;
    network_transport_t next = eth_eligible && (current == NETWORK_ETHERNET || !online) ? NETWORK_ETHERNET : lower;
#if CONFIG_CAB_ETHERNET_W5500
    bool configure_eth = next == NETWORK_ETHERNET && route_changes(current, next, wifi, eth);
    bool configure_wifi = (next == NETWORK_WIFI || lower == NETWORK_WIFI) &&
        route_changes(current, NETWORK_WIFI, wifi, eth);
#endif
    unlock_routes();

#if CONFIG_CAB_ETHERNET_W5500
    esp_netif_t *previous = NULL;
    bool selected = false;
    if (configure_eth) {
        selected = select_native(next, &previous);
        if (!selected) { ethernet_failed(); next = lower; }
    }
    if (next == NETWORK_WIFI && configure_wifi) {
        selected = select_native(next, &previous);
        if (!selected) next = cell ? NETWORK_CELLULAR : NETWORK_NONE;
    }
#endif

    lock_routes();
    now = esp_timer_get_time();
    expire_cell_locked(now);
    if (base != network_manager_generation() || revision != cell_revision ||
        wifi != runtime_wifi_epoch_locked() || eth != ethernet_link_session_locked()) {
        unlock_routes();
#if CONFIG_CAB_ETHERNET_W5500
        if (selected) native_restore(previous);
#endif
        return;
    }
    bool replace = route_changes(current, next, wifi, eth);
    wifi_epoch = wifi;
    if (replace) {
        invalidate_local();
        ethernet_epoch = eth;
        selected_cell_revision = next == NETWORK_CELLULAR ? cell_revision : 0;
        if (native_route(next)) native_default_unconfirmed = false;
        if (next == NETWORK_CELLULAR && current != NETWORK_CELLULAR) wifi_probe_at = now + WIFI_RECOVERY_INTERVAL_US;
        atomic_store(&route, next);
        atomic_store(&state, next == NETWORK_ETHERNET ? NETWORK_ETHERNET_ONLINE :
            next == NETWORK_WIFI ? NETWORK_WIFI_ONLINE : next == NETWORK_CELLULAR ? NETWORK_CELLULAR_ONLINE : NETWORK_UNAVAILABLE);
    } else if (current == NETWORK_CELLULAR && cell && wifi && now >= wifi_probe_at)
        atomic_store(&state, NETWORK_RECOVERING);
    else if (next == NETWORK_NONE && !wifi)
        atomic_store(&state, cell_post ? NETWORK_CELLULAR_CONNECTING : NETWORK_UNAVAILABLE);
    uint32_t committed_generation = network_manager_generation();
    unlock_routes();
    if (replace) route_event(next, committed_generation);
}

bool network_manager_server_result(uint32_t epoch, bool authenticated)
{
    lock_routes();
    expire_cell_locked(esp_timer_get_time());
    if (!current_locked(epoch)) {
        unlock_routes();
        return false;
    }
    network_transport_t used = network_manager_transport();
    if (authenticated) {
        if (used == NETWORK_WIFI) reset_wifi_backoff();
        atomic_store(&authenticated_epoch, epoch);
        atomic_store(&state, NETWORK_SERVER_READY);
    } else invalidate_local();
    unlock_routes();
    if (!authenticated) {
        if (used == NETWORK_WIFI) wifi_server_failed();
        if (used == NETWORK_ETHERNET) ethernet_failed();
        network_manager_refresh();
    }
    return true;
}

bool network_manager_server_online(void)
{
    lock_routes();
    expire_cell_locked(esp_timer_get_time());
    bool online = current_locked(atomic_load(&authenticated_epoch));
    unlock_routes();
    return online;
}
esp_err_t network_manager_post(const char *url, const char *json, const char *auth,
                               char *response, size_t capacity, int *status)
{
    if (!url || !json || !response || !capacity || !status) return ESP_ERR_INVALID_ARG;
    *status = 0; response[0] = 0;
    uint32_t epoch = network_manager_generation();
    network_manager_refresh();
    lock_routes();
    expire_cell_locked(esp_timer_get_time());
    bool current = current_locked(epoch);
    network_transport_t used = network_manager_transport();
    network_post_fn send = used == NETWORK_CELLULAR ? cell_post : https_post;
    unlock_routes();
    if (!current) return ESP_ERR_INVALID_STATE;
    if (!send) return ESP_ERR_NOT_SUPPORTED;
#if CONFIG_CAB_ETHERNET_W5500
    if (used == NETWORK_CELLULAR) https_release_idle_connection();
#endif
    esp_err_t err = send(url, json, auth, response, capacity, status);
    network_manager_refresh();
    if (!network_manager_is_current(epoch)) return ESP_ERR_INVALID_STATE;
    if (err != ESP_OK || *status == 401 || *status == 403 || *status >= 500) {
        (void)network_manager_server_result(epoch, false);
        return err != ESP_OK ? err : ESP_ERR_INVALID_RESPONSE;
    }
    return err;
}
