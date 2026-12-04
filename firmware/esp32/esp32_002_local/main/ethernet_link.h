#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"

/* start/stop/default/netif/ifname are serialized by the existing network owner,
 * never called on the event-loop task. Initialize esp_netif/default event loop
 * first. stop invalidates immediately; failed cleanup can be retried by stop.
 * No resource is allocated when disabled. No NVS or hardware defaults here. */
esp_err_t ethernet_link_start(void);
esp_err_t ethernet_link_stop(void);
bool ethernet_link_has_ip(void);
/* Boot-local, nonzero only for link + valid DHCP IPv4. Never wraps/reuses an
 * epoch, including stop/start; exhaustion fails closed until reboot. Not an
 * authenticated server session. */
uint32_t ethernet_link_session(void);
/* Pin the epoch through a local Manager commit. When both are needed, take
 * the Wi-Fi session mux first. Link callbacks only take the Ethernet lock. */
void ethernet_link_session_lock(void);
uint32_t ethernet_link_session_locked(void);
void ethernet_link_session_unlock(void);
/* Borrowed pointer: owner must not stop while using it. Only network manager
 * may promote the route. Merely obtaining DHCP never promotes Ethernet. */
esp_netif_t *ethernet_link_netif(void);
esp_err_t ethernet_link_get_ifname(char *out, size_t capacity);
esp_err_t ethernet_link_make_default(void);
