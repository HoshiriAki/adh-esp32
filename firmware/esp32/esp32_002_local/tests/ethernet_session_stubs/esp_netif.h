#pragma once
/* Opaque SDK boundary only; no alternate network/session implementation. */
#include "esp_err.h"
typedef struct esp_netif_obj esp_netif_t;
esp_netif_t *esp_netif_get_default_netif(void);
esp_err_t esp_netif_set_default_netif(esp_netif_t *netif);
