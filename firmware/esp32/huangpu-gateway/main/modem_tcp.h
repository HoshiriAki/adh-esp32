#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// One owner task, using one ML307R socket. UART2 must not have a second reader.
esp_err_t modem_tcp_init(void);
esp_err_t modem_tcp_connect(const char *host, uint16_t port, unsigned timeout_ms);
// Positive byte count for progress. -1 means an unusable stream; -2 means try again
// with the same bytes. Zero on receive means peer EOF.
int modem_tcp_send(const unsigned char *data, size_t len, unsigned timeout_ms);
int modem_tcp_receive(unsigned char *data, size_t len, unsigned timeout_ms);
void modem_tcp_close(void);
