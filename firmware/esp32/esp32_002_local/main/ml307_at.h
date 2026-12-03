#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef enum { ML307_DISABLED, ML307_PROBING, ML307_SIM_LOCKED, ML307_REGISTERING,
               ML307_REGISTERED_TLS_BLOCKED, ML307_RETRY, ML307_REGISTERED } ml307_state_t;
typedef struct { ml307_state_t state; bool sim_ready, registered, attached; unsigned rssi; } ml307_status_t;
/* Owns UART1, only configurable RX11/TX12 permitted. No power/EN assumption. */
esp_err_t ml307_at_start(void);
void ml307_at_status(ml307_status_t *out);
#include "ml307_socket.h"
/* Worker/session share one exclusive UART lease, release on same task. */
esp_err_t ml307_at_acquire(ml307_socket_t **socket);
void ml307_at_release(void);
/* ESP-side certificate/hostname verified TLS adapter candidate availability.
 * Requires live SIM + registration + attachment, never implies server ACK. */
bool ml307_at_https_available(void);
/* Pure parser: line excludes CR/LF. Unsolicited lines never count as command OK. */
void ml307_at_parse_line(ml307_status_t *status, const char *line);
/* Strict CCLK? local-time+quarter-hour-zone -> UTC, 2025..2037 only. */
bool ml307_at_parse_clock(const char *line, int64_t *utc_seconds);
/* Until safe explicit PDP-CID provisioning exists, custom APNs are rejected,
 * not silently replaced with operator defaults. NULL is an invalid argument. */
esp_err_t ml307_at_validate_apn(const char *apn);
/* Vendor cached HTTP receive state machine, kept separate from production TLS
 * authorization. Frames must be length-delimited by the UART owner, NOT split
 * on newlines inside MHTTPREAD binary payloads. This is not a TLS bypass API. */
typedef enum { ML307_HTTP_WAIT_RECV, ML307_HTTP_READ_BODY, ML307_HTTP_WAIT_OK,
               ML307_HTTP_COMPLETE, ML307_HTTP_FAILED } ml307_http_state_t;
typedef struct {
    ml307_http_state_t state;
    unsigned instance, status, expected, used;
    unsigned char body[1024];
} ml307_http_response_t;
void ml307_http_begin(ml307_http_response_t *response, unsigned instance);
esp_err_t ml307_http_feed_frame(ml307_http_response_t *response, const void *frame, unsigned length);
