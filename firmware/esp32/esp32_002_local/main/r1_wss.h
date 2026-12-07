#pragma once
#include <stddef.h>
#include "network_manager.h"

#define R1_WSS_MAX_JSON 4096u

typedef struct r1_wss r1_wss_t;

/* All calls for a connection, including close, belong to one task. A successful
 * upgrade authenticates the server via TLS, but does NOT authenticate a device
 * or establish an application session. https_origin is a DNS HTTPS origin. */
esp_err_t r1_wss_connect(network_transport_t route, const char *https_origin, r1_wss_t **out);
esp_err_t r1_wss_send(r1_wss_t *, const char *, size_t);
/* Positive JSON byte count (excluding the trailing NUL), 0 bounded no data,
 * -1 terminal failure/EOF. Use a R1_WSS_MAX_JSON+1 buffer for every legal size. */
int r1_wss_receive(r1_wss_t *, char *, size_t);
void r1_wss_close(r1_wss_t *);
