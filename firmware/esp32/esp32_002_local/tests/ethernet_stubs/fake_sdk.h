#pragma once
#include <stdbool.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_INVALID_RESPONSE 0x108
#define ESP_ERR_TIMEOUT 0x107
#define lwip_ntohl ntohl
typedef pthread_mutex_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
void test_port_enter(portMUX_TYPE *);
void test_port_exit(portMUX_TYPE *);
#define portENTER_CRITICAL(p) test_port_enter(p)
#define portEXIT_CRITICAL(p) test_port_exit(p)
#define pdMS_TO_TICKS(x) (x)
#define pdTRUE 1
#define pdFALSE 0
typedef unsigned TickType_t;
typedef void *EventGroupHandle_t;
EventGroupHandle_t xEventGroupCreate(void);
void vEventGroupDelete(EventGroupHandle_t);
unsigned xEventGroupSetBits(EventGroupHandle_t,unsigned);
unsigned xEventGroupClearBits(EventGroupHandle_t,unsigned);
unsigned xEventGroupWaitBits(EventGroupHandle_t,unsigned,int,int,unsigned);
typedef const char *esp_event_base_t;
#define ESP_EVENT_DEFINE_BASE(x) static const char *x = #x
extern const char *ETH_EVENT, *IP_EVENT;
#define ESP_EVENT_ANY_ID -1
#define ETHERNET_EVENT_START 0
#define ETHERNET_EVENT_STOP 1
#define ETHERNET_EVENT_CONNECTED 2
#define ETHERNET_EVENT_DISCONNECTED 3
#define IP_EVENT_ETH_GOT_IP 4
#define IP_EVENT_ETH_LOST_IP 5
typedef void (*fake_handler_t)(void*,esp_event_base_t,int32_t,void*);
typedef void *esp_event_handler_instance_t;
esp_err_t esp_event_handler_instance_register(esp_event_base_t,int,fake_handler_t,void*,esp_event_handler_instance_t*);
esp_err_t esp_event_handler_instance_unregister(esp_event_base_t,int,esp_event_handler_instance_t);
esp_err_t esp_event_post(esp_event_base_t,int,const void*,size_t,unsigned);
int64_t esp_timer_get_time(void);
typedef struct { uint32_t addr; } esp_ip4_addr_t;
typedef struct { esp_ip4_addr_t ip,netmask,gw; } esp_netif_ip_info_t;
#define LWIP_NETIF_EXT_STATUS_CALLBACK 1
#define LWIP_NSC_IPV4_ADDRESS_CHANGED 0x10
#define LWIP_NSC_IPV4_GATEWAY_CHANGED 0x20
#define LWIP_NSC_IPV4_NETMASK_CHANGED 0x40
#define LWIP_NSC_IPV4_SETTINGS_CHANGED 0x80
#define LWIP_NSC_IPV4_ADDR_VALID 0x400
typedef uint16_t netif_nsc_reason_t;
typedef union { int unused; } netif_ext_callback_args_t;
struct netif { esp_ip4_addr_t ip, netmask, gw; };
#define netif_ip4_addr(n) (&(n)->ip)
#define netif_ip4_netmask(n) (&(n)->netmask)
#define netif_ip4_gw(n) (&(n)->gw)
typedef void (*netif_ext_callback_fn)(struct netif*,netif_nsc_reason_t,const netif_ext_callback_args_t*);
typedef struct netif_ext_callback { netif_ext_callback_fn callback_fn; struct netif_ext_callback *next; } netif_ext_callback_t;
void netif_add_ext_callback(netif_ext_callback_t*,netif_ext_callback_fn);
void netif_remove_ext_callback(netif_ext_callback_t*);
typedef esp_err_t (*esp_netif_callback_fn)(void*);
esp_err_t esp_netif_tcpip_exec(esp_netif_callback_fn,void*);
typedef struct esp_netif_obj { struct netif impl; } esp_netif_t;
void *esp_netif_get_netif_impl(esp_netif_t*);
typedef struct { esp_netif_t *esp_netif; esp_netif_ip_info_t ip_info; bool ip_changed; } ip_event_got_ip_t;
typedef struct { int route_prio; } esp_netif_inherent_config_t;
typedef struct { const esp_netif_inherent_config_t *base; const void *stack; } esp_netif_config_t;
#define ESP_NETIF_INHERENT_DEFAULT_ETH() { .route_prio = 50 }
#define ESP_NETIF_NETSTACK_DEFAULT_ETH ((void*)1)
esp_netif_t *esp_netif_new(const esp_netif_config_t*);
void esp_netif_destroy(esp_netif_t*);
esp_err_t esp_netif_attach(esp_netif_t*,void*);
void esp_netif_action_stop(void*,esp_event_base_t,int32_t,void*);
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t*,char*);
esp_err_t esp_netif_set_default_netif(esp_netif_t*);
esp_netif_t *esp_netif_get_default_netif(void);
#define SPI2_HOST 1
#define SPI3_HOST 2
#define SPI_DMA_CH_AUTO 3
typedef struct { int mosi_io_num,miso_io_num,sclk_io_num,quadwp_io_num,quadhd_io_num; } spi_bus_config_t;
typedef struct { int mode,clock_speed_hz,spics_io_num,queue_size; } spi_device_interface_config_t;
esp_err_t spi_bus_initialize(int,const spi_bus_config_t*,int);
esp_err_t spi_bus_free(int);
#define GPIO_IS_VALID_GPIO(x) ((x)>=0 && (x)<=48 && ((x)<=21 || (x)>=26))
#define GPIO_IS_VALID_OUTPUT_GPIO(x) GPIO_IS_VALID_GPIO(x)
esp_err_t gpio_install_isr_service(int);
void gpio_uninstall_isr_service(void);
esp_err_t gpio_isr_handler_remove(int);
esp_err_t gpio_reset_pin(int);
#define ESP_MAC_ETH 3
#define ESP_MAC_WIFI_STA 0
esp_err_t esp_read_mac(uint8_t*,int);
typedef struct esp_eth_mac_s { esp_err_t (*del)(struct esp_eth_mac_s*); } esp_eth_mac_t;
typedef struct esp_eth_phy_s { esp_err_t (*del)(struct esp_eth_phy_s*); } esp_eth_phy_t;
typedef void *esp_eth_handle_t;
typedef void *esp_eth_netif_glue_handle_t;
typedef struct { int x; } eth_mac_config_t;
typedef struct { int reset_gpio_num; } eth_phy_config_t;
typedef struct { int int_gpio_num; uint32_t poll_period_ms; int spi_host_id; spi_device_interface_config_t *spi_devcfg; } eth_w5500_config_t;
typedef struct { esp_eth_mac_t *mac; esp_eth_phy_t *phy; } esp_eth_config_t;
#define ETH_MAC_DEFAULT_CONFIG() {0}
#define ETH_PHY_DEFAULT_CONFIG() { .reset_gpio_num = -1 }
#define ETH_W5500_DEFAULT_CONFIG(h,d) { .int_gpio_num=4, .spi_host_id=(h), .spi_devcfg=(d) }
#define ETH_DEFAULT_CONFIG(m,p) { (m),(p) }
#define ETH_CMD_S_MAC_ADDR 1
esp_eth_mac_t *esp_eth_mac_new_w5500(const eth_w5500_config_t*,const eth_mac_config_t*);
esp_eth_phy_t *esp_eth_phy_new_w5500(const eth_phy_config_t*);
esp_err_t esp_eth_driver_install(const esp_eth_config_t*,esp_eth_handle_t*);
esp_err_t esp_eth_driver_uninstall(esp_eth_handle_t);
esp_err_t esp_eth_start(esp_eth_handle_t);
esp_err_t esp_eth_stop(esp_eth_handle_t);
esp_err_t esp_eth_ioctl(esp_eth_handle_t,int,void*);
esp_eth_netif_glue_handle_t esp_eth_new_netif_glue(esp_eth_handle_t);
esp_err_t esp_eth_del_netif_glue(esp_eth_netif_glue_handle_t);
