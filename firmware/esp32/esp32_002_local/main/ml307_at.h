#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
typedef enum { ML307_DISABLED, ML307_PROBING, ML307_SIM_LOCKED, ML307_REGISTERING,
               ML307_REGISTERED_TLS_BLOCKED, ML307_RETRY, ML307_REGISTERED } ml307_state_t;
typedef enum { ML307_PDP_UNKNOWN = 0, ML307_PDP_INACTIVE,
               ML307_PDP_ACTIVE_WITHOUT_ADDRESS, ML307_PDP_READY } ml307_pdp_state_t;
/* Bounded readback of CID0 (initial context) and CID1..15, not provisioning. */
#define ML307_PDP_MAX_CONTEXTS 16
#define ML307_UART_NUMBER 2
#define ML307_UART_RX_GPIO 11
#define ML307_UART_TX_GPIO 12
#define ML307_UART_DEFAULT_BAUD 115200
#define ML307_UART_MIN_BAUD 9600
#define ML307_UART_MAX_BAUD 921600
typedef struct {
    unsigned cid;
    bool active;
    char ipv4[16], ipv6[46];
} ml307_pdp_context_t;
typedef struct {
    ml307_state_t state;
    bool sim_ready, registered, attached;
    bool registration_idle, attachment_reported;
    unsigned reg_status_plus_one; /* zero when the modem has not reported CEREG */
    unsigned rssi;
    ml307_pdp_state_t pdp_state;
    unsigned pdp_context_count, active_cid;
    /* Selected first active+addressed context; CID0 is valid only with READY. */
    char ipv4[16], ipv6[46], pdp_error[64];
    ml307_pdp_context_t pdp_contexts[ML307_PDP_MAX_CONTEXTS];
} ml307_status_t;
/* Owns UART2, only configurable RX11/TX12 permitted. UART0 debug, UART1 ISP
 * reserved. 115200 8N1 default; no power/EN assumption. */
esp_err_t ml307_at_start(void);
void ml307_at_status(ml307_status_t *out);
bool ml307_at_try_status(ml307_status_t *out);
/* Queue a one-shot offline recovery. Only the modem task can execute it. */
esp_err_t ml307_at_request_reregistration(void);
#include "ml307_socket.h"
/* Exclusive UART lease required. Only CGACT? and parameterless CGPADDR are
 * sent; terminal success and complete, consistent parse are both mandatory. */
esp_err_t ml307_at_query_pdp(ml307_socket_t *socket, ml307_status_t *status);
bool ml307_at_status_eligible(const ml307_status_t *status);
/* Worker/session share one exclusive UART lease, release on same task. */
esp_err_t ml307_at_acquire(ml307_socket_t **socket);
void ml307_at_release(void);
/* ESP-side certificate/hostname verified TLS adapter candidate availability.
 * Requires live SIM + registration + attachment + active addressed PDP,
 * never implies server ACK. */
bool ml307_at_https_available(void);
/* Pure parser: line excludes CR/LF. Unsolicited lines never count as command OK. */
void ml307_at_parse_line(ml307_status_t *status, const char *line);
/* ML307R CCLK? UTC calendar with local quarter-hour offset, 2025..2037. */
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
