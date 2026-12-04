#pragma once
#include <stddef.h>
#include "esp_err.h"
#include "config_store.h"

/* Callbacks run on the portal task: bounded RAM-only snapshot / enqueue ONLY.
 * Never stop the portal, connect WiFi, persist, or perform network I/O here.
 * status/scan must produce bounded, NUL-terminated, secret-free JSON.
 * status DTO: revision, identity_ready/device_id/model/hw_rev, origin/site,
 * state/error, checks.{wifi,dns,tls,auth,bootstrap,ready}; check values are
 * not_run/pending/pass/fail. scan DTO: {"networks":[{"ssid", "rssi", "auth"}]}.
 * submit receives temporary RAM, must COPY before return; never retain pointer.
 * Successful submit means queued only (HTTP 202), NOT verified/saved/READY.
 */
typedef struct provision_portal_ops_t {
    void *context;
    esp_err_t (*status)(void *, char *, size_t);
    esp_err_t (*scan)(void *, char *, size_t);
    esp_err_t (*submit)(void *, const config_setup_candidate_t *);
    esp_err_t (*cancel)(void *);
    esp_err_t (*rescan)(void *);
    /* Same five fields, enqueue-only; verification without persistence. */
    esp_err_t (*preverify)(void *, const config_setup_candidate_t *);
} provision_portal_ops_t;

/* Controller serializes lifecycle. Production accepts ONLY 192.168.4.1.
 * csrf_hex is exactly 64 lowercase hex characters, freshly generated per window.
 * Copies token/ops into RAM. No logging, persistence, CORS, or wildcard binds.
 * CMake must EMBED_TXTFILES "provisioning.html" (binary symbols below).
 * Controller waits >=150ms after accepted enqueue before stopping AP.
 */
esp_err_t provision_portal_start(const char *ap_ip, const char *csrf_hex,
                               const provision_portal_ops_t *ops);
esp_err_t provision_portal_stop(void);

#ifdef HOST_TEST
/* Test-only loopback transport; configure before start, high ports only.
 * Host/Origin checks still use exact configured address (optional :HTTP port).
 */
esp_err_t provision_portal_test_ports(unsigned http_port, unsigned dns_port);
#endif
