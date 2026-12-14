#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* Keep existing wire/debug enum values stable; Ethernet is an additive value. */
typedef enum { NETWORK_NONE, NETWORK_WIFI, NETWORK_CELLULAR, NETWORK_ETHERNET } network_transport_t;
typedef enum { NETWORK_INITIALIZING, NETWORK_WIFI_CONNECTING, NETWORK_WIFI_ONLINE,
    NETWORK_CELLULAR_CONNECTING, NETWORK_CELLULAR_ONLINE, NETWORK_SERVER_HANDSHAKE,
    NETWORK_SERVER_READY, NETWORK_UNAVAILABLE, NETWORK_RECOVERING,
    NETWORK_ETHERNET_ONLINE } network_state_t;
/* Worker-owned candidate: neither link/IP nor a failed probe cuts an active
 * lower-priority session. Promotion requires both ACKs in the next generation. */
bool network_manager_ethernet_recovery_due(void);
void network_manager_defer_ethernet_recovery(void);
typedef struct { void *previous_default; } network_ethernet_promotion_t;
bool network_manager_confirm_ethernet_recovery(uint32_t active_generation, uint32_t ethernet_epoch,
                                               network_ethernet_promotion_t *promotion);
/* Called by the selection worker if the committed link is lost before adoption. */
void network_manager_reject_ethernet_recovery(network_ethernet_promotion_t promotion);
network_state_t network_manager_state(void);
bool network_manager_handshaking(uint32_t generation);
/* Candidate IP is insufficient. Call only AFTER a separate authenticated,
 * full application handshake over WiFi succeeds. Active cellular stays intact
 * until then. No speculative cutback occurs. */
bool network_manager_confirm_wifi_recovery(uint32_t active_generation, uint32_t wifi_epoch);
/* Cellular recovery candidates use a separate fixed 60s probe clock. */
bool network_manager_wifi_recovery_due(void);
void network_manager_defer_wifi_recovery(void);
/* One network worker owns route selection; invalidate may run in the Wi-Fi event task. */
void network_manager_invalidate(void);
/* WifiLink calls under its session mux after publishing epoch/validity changes.
 * Atomic-only; must never invoke availability callbacks or acquire that mux. */
void network_manager_wifi_changed_locked(void);
/* The modem publishes ready renewals and loss after checking PDP eligibility. */
void network_manager_publish_cellular(bool ready);
bool network_manager_cellular_available(void);
uint32_t network_manager_generation(void);
bool network_manager_is_current(uint32_t generation);
network_transport_t network_manager_transport(void);
/* Link/PDP qualification only selects a candidate, not server online. A failed
 * WiFi server exchange backs off 1/2/4/8/16/32/60s (then capped at 60s).
 * Without a usable fallback, NONE blocks all requests before that deadline.
 * A WiFi link epoch change or authenticated WiFi session resets this backoff. */
void network_manager_refresh(void);
esp_err_t network_manager_post(const char *url, const char *json, const char *authorization,
                               char *response, size_t capacity, int *status);
/* A platform adapter may bind a CERTIFICATE + HOSTNAME verified AT HTTPS
 * transport. Never bind a mere registered modem or insecure HTTP implementation.
 * post is not retried automatically: the caller controls idempotency. */
typedef esp_err_t (*network_post_fn)(const char *, const char *, const char *, char *, size_t, int *);
void network_manager_set_cell_transport(network_post_fn post);
/* Only a validated application response establishes server reachability. */
bool network_manager_server_result(uint32_t generation, bool authenticated);
bool network_manager_server_online(void);
#if CONFIG_CAB_ETHERNET_ONLY
/* Track only actual locker poll attempts. Session heartbeats cannot mask a
 * continuously failing business endpoint. Called from the single ERP worker. */
typedef struct {
    const char *request, *stage; /* immutable literals, never endpoint/credential data */
    uint64_t uptime_ms;
    uint32_t duration_ms;
    unsigned retries;
    bool reused;
} network_wired_failure_t;
network_wired_failure_t network_manager_last_wired_failure(void);
typedef struct {
    uint32_t poll, result;
    bool last_result;
    unsigned attempt;
    int main_dns_ms, backup_dns_ms, tcp_tls_ms, first_ms, valid_ms, total_ms;
} network_cold_retry_stats_t;
typedef struct {
    uint32_t used, recovered, escalated, edge_poll, edge_result;
    network_cold_retry_stats_t cold;
} network_lease_retry_stats_t;
network_lease_retry_stats_t network_manager_lease_retry_stats(void);
/* Only the ERP worker completes the retry after parsing the business reply. */
bool network_manager_finish_lease_retry(bool valid);
void network_manager_note_poll(bool valid);
bool network_manager_poll_stalled(unsigned now, unsigned limit);
#endif

/* Boot-monotonic seconds at the last validated active server acknowledgement. */
uint32_t network_manager_last_ack_sec(void);
network_transport_t network_manager_last_ack_route(void);
