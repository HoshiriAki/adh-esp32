#include "ethernet_link.h"
#include "ethernet_observation.h"
#include "sdkconfig.h"
#include <string.h>

#if CONFIG_CAB_ETHERNET_W5500 && CONFIG_CAB_ETHERNET_HARDWARE_CONFIRMED
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_eth.h"
#include "esp_eth_mac_spi.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif_defaults.h"
#include "esp_netif_net_stack.h"
#include "lwip/netif.h"
#include "lwip/dhcp.h"
#if !LWIP_NETIF_EXT_STATUS_CALLBACK
#error "W5500 generation safety requires native lwIP extended netif callbacks"
#endif
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "lwip/def.h"
#include <stdatomic.h>

#define ETH_SPI_HOST (CONFIG_CAB_ETHERNET_SPI_HOST == 2 ? SPI2_HOST : SPI3_HOST)
ESP_EVENT_DEFINE_BASE(CAB_ETH_FENCE);
static portMUX_TYPE state_lock = portMUX_INITIALIZER_UNLOCKED;
static bool accepting, link_up, ready, exhausted;
static uint32_t generation;
static esp_netif_ip_info_t address, observed_address;
static bool observed_dhcp;
static struct netif *observed_netif;
static netif_ext_callback_t address_callback;
static bool address_callback_registered;
static esp_netif_t *netif;
static esp_eth_mac_t *mac;
static esp_eth_phy_t *phy;
static esp_eth_handle_t driver;
static esp_eth_netif_glue_handle_t glue;
static bool bus_owned, isr_owned, start_attempted, install_attempted;
static esp_event_handler_instance_t eth_handler, ip_handler, fence_handler;
static EventGroupHandle_t fence_events;
static uint32_t fence_sequence;
static _Atomic uint32_t fence_ack;

static void invalidate_locked(void)
{
    ready = false;
    memset(&address, 0, sizeof address);
}

static bool valid_ip(const esp_netif_ip_info_t *info)
{
    uint32_t ip = lwip_ntohl(info->ip.addr);
    return ip != 0 && ip != UINT32_MAX && (ip >> 24) != 0 &&
           (ip >> 24) != 127 && (ip >> 28) < 14;
}

static void admit_address_locked(const esp_netif_ip_info_t *ip)
{
    if (ready && !memcmp(&address, ip, sizeof address)) return;
    invalidate_locked();
    if (generation == UINT32_MAX) exhausted = true;
    if (exhausted) return;
    ++generation;
    address = *ip;
    ready = true;
}

/* The TCPIP callback sees zero/change immediately, before delayed LOST_IP.
 * DHCP bind also sets lwIP's BOUND state before its IPv4-valid callback. That
 * sample can confirm a lease if ESP-IDF's zero-wait GOT_IP post is dropped. */
static void address_changed(struct netif *impl, netif_nsc_reason_t reason,
                            const netif_ext_callback_args_t *args)
{
    (void)args;
    const netif_nsc_reason_t changed = LWIP_NSC_IPV4_ADDRESS_CHANGED |
        LWIP_NSC_IPV4_NETMASK_CHANGED | LWIP_NSC_IPV4_GATEWAY_CHANGED;
    if (impl != observed_netif || !(reason & (changed | LWIP_NSC_IPV4_ADDR_VALID))) return;
    bool native_link = netif_is_link_up(impl);
    esp_netif_ip_info_t live = {0};
    if (native_link) {
        live.ip.addr = netif_ip4_addr(impl)->addr;
        live.netmask.addr = netif_ip4_netmask(impl)->addr;
        live.gw.addr = netif_ip4_gw(impl)->addr;
    }
    bool dhcp = (reason & LWIP_NSC_IPV4_ADDR_VALID) && valid_ip(&live) && dhcp_supplied_address(impl);
    portENTER_CRITICAL(&state_lock);
    if (!native_link || (reason & changed) || (observed_dhcp && !dhcp)) invalidate_locked();
    observed_address = live;
    observed_dhcp = dhcp;
    if (accepting && link_up && dhcp) admit_address_locked(&live);
    portEXIT_CRITICAL(&state_lock);
}

/* Both callbacks execute through the public synchronous TCPIP-context API.
 * In particular esp_netif_get_netif_impl is NOT called from the event task. */
static esp_err_t register_address_callback(void *unused)
{
    (void)unused;
    observed_netif = esp_netif_get_netif_impl(netif);
    if (!observed_netif) return ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&state_lock);
    observed_address.ip.addr = netif_ip4_addr(observed_netif)->addr;
    observed_address.netmask.addr = netif_ip4_netmask(observed_netif)->addr;
    observed_address.gw.addr = netif_ip4_gw(observed_netif)->addr;
    observed_dhcp = false;
    invalidate_locked();
    portEXIT_CRITICAL(&state_lock);
    netif_add_ext_callback(&address_callback, address_changed);
    address_callback_registered = true;
    return ESP_OK;
}
static esp_err_t remove_address_callback(void *unused)
{
    (void)unused;
    netif_remove_ext_callback(&address_callback);
    address_callback_registered = false;
    observed_netif = NULL;
    portENTER_CRITICAL(&state_lock);
    memset(&observed_address, 0, sizeof observed_address);
    observed_dhcp = false;
    invalidate_locked();
    portEXIT_CRITICAL(&state_lock);
    return ESP_OK;
}

static void event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == CAB_ETH_FENCE) {
        if (data) atomic_store(&fence_ack, *(uint32_t *)data);
        xEventGroupSetBits(fence_events, 1);
        return;
    }
    portENTER_CRITICAL(&state_lock);
    if (accepting && data) {
        if (base == ETH_EVENT && *(esp_eth_handle_t *)data == driver) {
            if (id == ETHERNET_EVENT_CONNECTED) {
                if (!link_up) {
                    invalidate_locked();
                    link_up = true;
                    /* SDK glue can finish DHCP before this handler runs. */
                    if (observed_dhcp) admit_address_locked(&observed_address);
                }
            } else if (id == ETHERNET_EVENT_DISCONNECTED || id == ETHERNET_EVENT_STOP) {
                link_up = false;
                observed_dhcp = false;
                memset(&observed_address, 0, sizeof observed_address);
                invalidate_locked();
            }
        } else if (base == IP_EVENT) {
            const ip_event_got_ip_t *event = data;
            if (event->esp_netif == netif) {
                if (id == IP_EVENT_ETH_LOST_IP) {
                    if (!observed_dhcp) invalidate_locked();
                } else if (id == IP_EVENT_ETH_GOT_IP && link_up && valid_ip(&observed_address) &&
                    !memcmp(&observed_address, &event->ip_info, sizeof observed_address)) {
                    admit_address_locked(&event->ip_info);
                }
            }
        }
    }
    portEXIT_CRITICAL(&state_lock);
}

static esp_err_t fence(void)
{
    if (!fence_handler) return ESP_OK;
    if (fence_sequence == UINT32_MAX) return ESP_ERR_INVALID_STATE;
    uint32_t token = ++fence_sequence;
    xEventGroupClearBits(fence_events, 1);
    esp_err_t err = esp_event_post(CAB_ETH_FENCE, 0, &token, sizeof token, pdMS_TO_TICKS(2000));
    if (err != ESP_OK) return err;
    int64_t deadline = esp_timer_get_time() + 2000000;
    while (atomic_load(&fence_ack) != token) {
        int64_t left = deadline - esp_timer_get_time();
        if (left <= 0) return ESP_ERR_TIMEOUT;
        xEventGroupWaitBits(fence_events, 1, pdTRUE, pdFALSE,
                            pdMS_TO_TICKS((uint32_t)((left + 999) / 1000)) + 1);
    }
    return ESP_OK;
}

/* Actual occupied resources: USB19/20, ML307 UART2 RX11/TX12, UART0
 * TX43/RX44, RGB48; straps0/3/45/46 and module flash/PSRAM26..37 are
 * excluded, independently of whether a particular profile uses them today.
 * No GPIO is chosen by this check. SDK validates remaining S3 GPIOs. */
static bool pin_ok(int pin, bool output)
{
    if (pin < 0 || !GPIO_IS_VALID_GPIO(pin) || (output && !GPIO_IS_VALID_OUTPUT_GPIO(pin))) return false;
    return pin != 0 && pin != 3 && pin != 11 && pin != 12 && pin != 19 && pin != 20 &&
           pin != 43 && pin != 44 && pin != 45 && pin != 46 && pin != 48 && !(pin >= 26 && pin <= 37);
}
static bool config_ok(void)
{
    const int pins[] = { CONFIG_CAB_ETHERNET_SCLK_GPIO, CONFIG_CAB_ETHERNET_MOSI_GPIO,
        CONFIG_CAB_ETHERNET_MISO_GPIO, CONFIG_CAB_ETHERNET_CS_GPIO,
        CONFIG_CAB_ETHERNET_INT_GPIO, CONFIG_CAB_ETHERNET_RESET_GPIO };
    for (unsigned i = 0; i < 6; ++i) {
        if (i >= 4 && pins[i] == -1) continue;
        if (!pin_ok(pins[i], i != 2 && i != 4)) return false;
        for (unsigned j = 0; j < i; ++j) if (pins[i] == pins[j]) return false;
    }
    return true;
}

esp_err_t ethernet_link_stop(void)
{
    portENTER_CRITICAL(&state_lock);
    accepting = false;
    link_up = false;
    invalidate_locked();
    portEXIT_CRITICAL(&state_lock);
    esp_err_t error = ESP_OK;
    if (address_callback_registered) {
        error = esp_netif_tcpip_exec(remove_address_callback, NULL);
        if (error != ESP_OK) return error; /* callback/core barrier before free */
    }
    if (driver && start_attempted) {
        /* IDF start can fail after its FSM enters START. stop can fail after
         * entering STOP (e.g. inactive timer). Still try safe uninstall below. */
        error = esp_eth_stop(driver);
        start_attempted = false;
    }
    if (netif) esp_netif_action_stop(netif, NULL, 0, NULL);
    esp_err_t drained = fence();
    if (drained != ESP_OK) return drained; /* retain objects until callbacks drain */
    if (eth_handler) {
        esp_event_handler_instance_unregister(ETH_EVENT, ESP_EVENT_ANY_ID, eth_handler);
        eth_handler = NULL;
    }
    if (ip_handler) {
        esp_event_handler_instance_unregister(IP_EVENT, ESP_EVENT_ANY_ID, ip_handler);
        ip_handler = NULL;
    }
    if (glue) { esp_eth_del_netif_glue(glue); glue = NULL; }
    if (driver) {
        esp_err_t err = esp_eth_driver_uninstall(driver);
        if (err != ESP_OK) return err; /* never delete an in-use MAC/bus */
        driver = NULL;
    } else if (install_attempted) {
        /* IDF5.5.6 install's error path frees its mediator, without deinit.
         * Never call mac/phy->deinit against that dangling mediator. Their
         * destructors release tasks/timers/SPI; remove installed IRQ first. */
        if (CONFIG_CAB_ETHERNET_INT_GPIO >= 0) {
            gpio_isr_handler_remove(CONFIG_CAB_ETHERNET_INT_GPIO);
            gpio_reset_pin(CONFIG_CAB_ETHERNET_INT_GPIO);
        }
    }
    /* Native W5500 PHY deinit does not release its hardware reset GPIO. */
    if (install_attempted && CONFIG_CAB_ETHERNET_RESET_GPIO >= 0)
        gpio_reset_pin(CONFIG_CAB_ETHERNET_RESET_GPIO);
    install_attempted = false;
    if (mac) { mac->del(mac); mac = NULL; }
    if (phy) { phy->del(phy); phy = NULL; }
    if (netif) { esp_netif_destroy(netif); netif = NULL; }
    drained = fence(); /* flush any final lost-IP event before a new netif */
    if (drained != ESP_OK) return drained;
    if (fence_handler) {
        esp_event_handler_instance_unregister(CAB_ETH_FENCE, 0, fence_handler);
        fence_handler = NULL;
    }
    if (fence_events) { vEventGroupDelete(fence_events); fence_events = NULL; }
    if (bus_owned) {
        esp_err_t err = spi_bus_free(ETH_SPI_HOST);
        if (err != ESP_OK) return err;
        bus_owned = false;
    }
    if (isr_owned) { gpio_uninstall_isr_service(); isr_owned = false; }
    return error;
}

esp_err_t ethernet_link_start(void)
{
    if (driver || netif || bus_owned || fence_events) return ESP_ERR_INVALID_STATE;
    if (!config_ok() || exhausted) return ESP_ERR_INVALID_STATE;
    esp_err_t err;
    uint8_t eth_mac[6], sta_mac[6];
    if ((err = esp_read_mac(eth_mac, ESP_MAC_ETH)) != ESP_OK) return err;
    if ((err = esp_read_mac(sta_mac, ESP_MAC_WIFI_STA)) != ESP_OK) return err;
    if (!memcmp(eth_mac, sta_mac, 6) || (eth_mac[0] & 1)) return ESP_ERR_INVALID_STATE;
    spi_bus_config_t bus = { .mosi_io_num = CONFIG_CAB_ETHERNET_MOSI_GPIO,
        .miso_io_num = CONFIG_CAB_ETHERNET_MISO_GPIO, .sclk_io_num = CONFIG_CAB_ETHERNET_SCLK_GPIO,
        .quadwp_io_num = -1, .quadhd_io_num = -1 };
    err = spi_bus_initialize(ETH_SPI_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) return err; /* occupied bus is not ours; never free it */
    bus_owned = true;
    if (CONFIG_CAB_ETHERNET_INT_GPIO >= 0) {
        err = gpio_install_isr_service(0);
        if (err == ESP_OK) isr_owned = true;
        else if (err != ESP_ERR_INVALID_STATE) goto fail;
    }
    spi_device_interface_config_t device = { .mode = 0,
        .clock_speed_hz = CONFIG_CAB_ETHERNET_SPI_CLOCK_MHZ * 1000000,
        .spics_io_num = CONFIG_CAB_ETHERNET_CS_GPIO, .queue_size = 20 };
    eth_w5500_config_t chip = ETH_W5500_DEFAULT_CONFIG(ETH_SPI_HOST, &device);
    chip.int_gpio_num = CONFIG_CAB_ETHERNET_INT_GPIO;
    chip.poll_period_ms = chip.int_gpio_num < 0 ? CONFIG_CAB_ETHERNET_POLL_MS : 0;
    eth_mac_config_t mc = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t pc = ETH_PHY_DEFAULT_CONFIG();
    pc.reset_gpio_num = CONFIG_CAB_ETHERNET_RESET_GPIO;
    mac = esp_eth_mac_new_w5500(&chip, &mc);
    phy = esp_eth_phy_new_w5500(&pc);
    if (!mac || !phy) { err = ESP_ERR_NO_MEM; goto fail; }
    esp_eth_config_t eth = ETH_DEFAULT_CONFIG(mac, phy);
    install_attempted = true;
    if ((err = esp_eth_driver_install(&eth, &driver)) != ESP_OK) goto fail;
    if ((err = esp_eth_ioctl(driver, ETH_CMD_S_MAC_ADDR, eth_mac)) != ESP_OK) goto fail;
    esp_netif_inherent_config_t inherent = ESP_NETIF_INHERENT_DEFAULT_ETH();
    inherent.route_prio = 5; /* below STA100/AP10; explicit promote is owner's job */
    esp_netif_config_t nc = { .base = &inherent, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH };
    netif = esp_netif_new(&nc);
    if (!netif) { err = ESP_ERR_NO_MEM; goto fail; }
    glue = esp_eth_new_netif_glue(driver);
    if (!glue) { err = ESP_ERR_NO_MEM; goto fail; }
    if ((err = esp_netif_attach(netif, glue)) != ESP_OK) goto fail;
    if ((err = esp_netif_tcpip_exec(register_address_callback, NULL)) != ESP_OK) goto fail;
    fence_events = xEventGroupCreate();
    if (!fence_events) { err = ESP_ERR_NO_MEM; goto fail; }
    if ((err = esp_event_handler_instance_register(CAB_ETH_FENCE, 0, event_handler, NULL, &fence_handler)) != ESP_OK) goto fail;
    if ((err = esp_event_handler_instance_register(ETH_EVENT, ESP_EVENT_ANY_ID, event_handler, NULL, &eth_handler)) != ESP_OK) goto fail;
    if ((err = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, event_handler, NULL, &ip_handler)) != ESP_OK) goto fail;
    portENTER_CRITICAL(&state_lock);
    accepting = true;
    link_up = false;
    invalidate_locked();
    portEXIT_CRITICAL(&state_lock);
    start_attempted = true;
    if ((err = esp_eth_start(driver)) != ESP_OK) goto fail;
    return ESP_OK;
fail:
    (void)ethernet_link_stop(); /* preserve original init failure, never fake ready */
    return err;
}

ethernet_observation_t ethernet_link_observation(void)
{
    portENTER_CRITICAL(&state_lock);
    ethernet_observation_t snapshot = { .initialized = accepting, .link_up = link_up,
        .dhcp_bound = observed_dhcp, .address_ready = ready };
    portEXIT_CRITICAL(&state_lock);
    return snapshot;
}
void ethernet_link_session_lock(void) { portENTER_CRITICAL(&state_lock); }
void ethernet_link_session_unlock(void) { portEXIT_CRITICAL(&state_lock); }
uint32_t ethernet_link_session_locked(void)
{
    return accepting && link_up && ready && !exhausted ? generation : 0;
}
bool ethernet_link_has_ip(void) { return ethernet_link_session() != 0; }
esp_netif_t *ethernet_link_netif(void) { return netif; }
esp_err_t ethernet_link_get_ifname(char *out, size_t capacity)
{
    if (!out || capacity < 6) return ESP_ERR_INVALID_ARG;
    out[0] = 0;
    return netif ? esp_netif_get_netif_impl_name(netif, out) : ESP_ERR_INVALID_STATE;
}
esp_err_t ethernet_link_make_default(void)
{
    return ethernet_link_has_ip() && netif ? esp_netif_set_default_netif(netif) : ESP_ERR_INVALID_STATE;
}
#else
ethernet_observation_t ethernet_link_observation(void) { return (ethernet_observation_t){0}; }
esp_err_t ethernet_link_start(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t ethernet_link_stop(void) { return ESP_OK; }
bool ethernet_link_has_ip(void) { return false; }
void ethernet_link_session_lock(void) {}
void ethernet_link_session_unlock(void) {}
uint32_t ethernet_link_session_locked(void) { return 0; }
esp_netif_t *ethernet_link_netif(void) { return NULL; }
esp_err_t ethernet_link_get_ifname(char *out, size_t capacity)
{
    if (out && capacity) out[0] = 0;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t ethernet_link_make_default(void) { return ESP_ERR_NOT_SUPPORTED; }
#endif


uint32_t ethernet_link_session(void)
{
    ethernet_link_session_lock();
    uint32_t epoch = ethernet_link_session_locked();
    ethernet_link_session_unlock();
    return epoch;
}
