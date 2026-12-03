#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Start a direct-port USB host with one provisioned VID/PID/interface tuple. */
esp_err_t hx118_host_start(uint16_t vid, uint16_t pid, uint8_t interface_number);
/* Enumerate and report matching descriptors without opening a VCP. */
esp_err_t hx118_host_probe(uint16_t vid, uint16_t pid);
typedef struct {
    uint16_t expected_vid, expected_pid;
    uint16_t last_vid, last_pid;
    bool seen;
    char interfaces[160];
} hx118_probe_status_t;

/* A snapshot of the latest USB enumeration in this boot's probe session. */
bool hx118_host_probe_status(hx118_probe_status_t *out);
bool hx118_host_connected(void);
/* Zero while offline. Each opened connection has a different generation. */
uint32_t hx118_host_generation(void);

/* rx_cap is the normal response length; an RTU exception can return 5 bytes.
 * possibly_sent remains true once the USB transmit call has begun, even if
 * the OUT transfer itself reports failure. There is no retry.
 */
esp_err_t hx118_exchange(const uint8_t *tx, size_t tx_len, uint8_t *rx,
                         size_t rx_cap, size_t *rx_len, uint32_t timeout_ms,
                         bool *possibly_sent);
esp_err_t hx118_exchange_at_generation(const uint8_t *tx, size_t tx_len,
                                       uint8_t *rx, size_t rx_cap, size_t *rx_len,
                                       uint32_t timeout_ms, bool *possibly_sent,
                                       uint32_t required_generation);
/* Final guard runs under the USB session lock immediately before submission.
 * Callback must be bounded/nonblocking. False before submission means not sent.
 * Network/lease invalidation after submission does not erase valid ACK evidence;
 * transport failure without a verified ACK is ambiguous (possibly_sent=true).
 * Authorization linearizes at this final guard, not at the physical UART edge. */
esp_err_t hx118_exchange_at_generation_guarded(const uint8_t *tx, size_t tx_len,
                                       uint8_t *rx, size_t rx_cap, size_t *rx_len,
                                       uint32_t timeout_ms, bool *possibly_sent,
                                       uint32_t required_generation,
                                       bool (*may_send)(const void *), const void *context);
