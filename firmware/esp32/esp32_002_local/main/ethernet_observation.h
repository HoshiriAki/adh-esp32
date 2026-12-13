#pragma once
#include <stdint.h>

/* Last values observed by the ESP-IDF link and lwIP DHCP callbacks.
 * Reading the snapshot performs no hardware I/O and never takes the SPI bus. */
typedef struct {
    uint8_t initialized, link_up, dhcp_bound, address_ready;
} ethernet_observation_t;

ethernet_observation_t ethernet_link_observation(void);
