#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef enum provision_check_t {
    PROVISION_CHECK_NOT_RUN, PROVISION_CHECK_PENDING, PROVISION_CHECK_PASS, PROVISION_CHECK_FAIL
} provision_check_t;
typedef enum provision_error_layer_t {
    PROVISION_ERROR_NONE, PROVISION_ERROR_INPUT, PROVISION_ERROR_IDENTITY_MISSING,
    PROVISION_ERROR_WIFI_EPOCH, PROVISION_ERROR_TIME_UNAVAILABLE, PROVISION_ERROR_DNS,
    PROVISION_ERROR_TLS_NOT_VERIFIED, PROVISION_ERROR_TLS_CERTIFICATE,
    PROVISION_ERROR_HTTP, PROVISION_ERROR_AUTH, PROVISION_ERROR_BOOTSTRAP,
    PROVISION_ERROR_READY, PROVISION_ERROR_RANDOM
} provision_error_layer_t;
typedef struct server_provision_result_t {
    provision_check_t dns, tls, auth, bootstrap, ready;
    int http_status;
    esp_err_t error;
    provision_error_layer_t layer;
} server_provision_result_t;
/* Maintenance owner only: ERP must be quiesced. No config/session publication.
 * Site is LOCAL syntax validation only: current ACKs do not bind a site.
 * Caller must establish trusted SNTP time after candidate DHCP. */
esp_err_t server_session_provision_probe(const char *origin, const char *site,
    const char *access_key, uint32_t wifi_epoch, server_provision_result_t *result);
/* Version 1, no automatic fallback to legacy ERP. Single network-task owner. */
esp_err_t server_session_init(void);
esp_err_t server_session_tick(bool adh_online, bool adh_qualified, bool adh_busy);
bool server_session_ready(void);
#if CONFIG_CAB_ETHERNET_ONLY
int64_t server_session_retry_until(uint32_t generation);
#endif
uint32_t server_session_generation(void);
bool server_session_command_allowed(uint32_t generation);
const char *server_session_id(void);
bool server_session_legacy_mode(void);
void server_session_poll_response(uint32_t generation);
/* Authenticated shared device endpoints; same origin and ERP credentials. */
esp_err_t server_session_post(const char *operation, const char *json, char *response, unsigned capacity);
