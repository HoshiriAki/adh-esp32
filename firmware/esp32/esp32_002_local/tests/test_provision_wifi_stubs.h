#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <arpa/inet.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 1
#define ESP_ERR_INVALID_ARG 2
#define ESP_ERR_INVALID_STATE 3
#define ESP_ERR_TIMEOUT 4
#define ESP_ERR_WIFI_NOT_STARTED 5
#define ESP_ERR_NVS_NOT_FOUND 6
#define ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED 7
#define ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED 8
#ifndef CONFIG_CAB_ERP_GATEWAY
#define CONFIG_CAB_ERP_GATEWAY 0
#endif
typedef enum { NETWORK_NONE, NETWORK_WIFI, NETWORK_CELLULAR, NETWORK_ETHERNET } network_transport_t;
network_transport_t network_manager_transport(void);
void network_manager_invalidate(void);
void network_manager_wifi_changed_locked(void);
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(p) ((void)(p))
#define portEXIT_CRITICAL(p) ((void)(p))
#define BIT0 1u
#define BIT1 2u
#define BIT2 4u
#define BIT3 8u
#define BIT4 16u
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(x) (x)
typedef uint32_t TickType_t;
typedef uint32_t EventBits_t;
typedef struct { uint32_t bits; } *EventGroupHandle_t;
typedef void *SemaphoreHandle_t;
typedef void *TaskHandle_t;
typedef const char *esp_event_base_t;
extern esp_event_base_t WIFI_EVENT, IP_EVENT;
#define ESP_EVENT_DEFINE_BASE(x) esp_event_base_t x = #x
#define ESP_EVENT_ANY_ID -1
#define WIFI_EVENT_STA_START 1
#define WIFI_EVENT_STA_CONNECTED 2
#define WIFI_EVENT_STA_DISCONNECTED 3
#define WIFI_EVENT_SCAN_DONE 4
#define IP_EVENT_STA_GOT_IP 5
#define IP_EVENT_STA_LOST_IP 6
#define WIFI_REASON_AUTH_FAIL 202
#define WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT 15
#define WIFI_REASON_HANDSHAKE_TIMEOUT 204
#define WIFI_REASON_802_1X_AUTH_FAILED 23
#define WIFI_REASON_NO_AP_FOUND 201
#define WIFI_MODE_STA 1
#define WIFI_MODE_AP 2
#define WIFI_IF_STA 0
#define WIFI_IF_AP 1
#define WIFI_STORAGE_RAM 1
#define WIFI_AUTH_OPEN 0
#define WIFI_AUTH_WPA2_PSK 3
#define WIFI_CIPHER_TYPE_CCMP 4
#define WIFI_PS_NONE 0
#define WIFI_SCAN_TYPE_ACTIVE 0
#define WIFI_INIT_CONFIG_DEFAULT() {0}
#define LED_WIFI_IP 1
#define RUNTIME_EVENT_WIFI 1
#define ESP_LOGI(tag,...) ((void)(tag))
#define ESP_LOGW(tag,...) ((void)(tag))
#define ESP_LOGE(tag,...) ((void)(tag))
#define IPSTR "%u.%u.%u.%u"
#define IP2STR(ip) ((const unsigned char *)&(ip)->addr)[0],((const unsigned char *)&(ip)->addr)[1],((const unsigned char *)&(ip)->addr)[2],((const unsigned char *)&(ip)->addr)[3]
#define IP4_ADDR(ip,a,b,c,d) ((ip)->addr = htonl(((uint32_t)(a)<<24)|((b)<<16)|((c)<<8)|(d)))
#define esp_netif_htonl(x) htonl(x)
#define ESP_IP4TOADDR(a,b,c,d) htonl(((uint32_t)(a)<<24)|((b)<<16)|((c)<<8)|(d))
typedef struct { uint32_t addr; } esp_ip4_addr_t;
typedef struct { esp_ip4_addr_t ip, netmask, gw; } esp_netif_ip_info_t;
typedef struct { int kind; esp_netif_ip_info_t ip; } esp_netif_t;
typedef struct { esp_netif_t *esp_netif; esp_netif_ip_info_t ip_info; } ip_event_got_ip_t;
typedef struct { uint8_t reason; } wifi_event_sta_disconnected_t;
typedef struct { uint8_t ssid[32], ssid_len, bssid[6]; } wifi_event_sta_connected_t;
typedef struct { uint8_t ssid[33], bssid[6]; int rssi, authmode; } wifi_ap_record_t;
typedef struct { int unused; } wifi_init_config_t;
typedef union {
 struct { uint8_t ssid[32], password[64]; struct { int authmode; } threshold; } sta;
 struct { uint8_t ssid[32], password[64], ssid_len; int authmode, pairwise_cipher, channel, max_connection; } ap;
} wifi_config_t;
typedef struct { bool show_hidden; int scan_type; struct { struct { unsigned min,max; } active; } scan_time; } wifi_scan_config_t;
EventGroupHandle_t xEventGroupCreate(void);
EventBits_t xEventGroupClearBits(EventGroupHandle_t,EventBits_t);
EventBits_t xEventGroupSetBits(EventGroupHandle_t,EventBits_t);
EventBits_t xEventGroupGetBits(EventGroupHandle_t);
EventBits_t xEventGroupWaitBits(EventGroupHandle_t,EventBits_t,int,int,TickType_t);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
int xSemaphoreTake(SemaphoreHandle_t,TickType_t);
int xSemaphoreGive(SemaphoreHandle_t);
void vSemaphoreDelete(SemaphoreHandle_t);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
int xTaskCreate(void (*)(void *),const char *,unsigned,void *,unsigned,TaskHandle_t *);
void vTaskDelay(TickType_t);
esp_err_t esp_netif_init(void);
esp_err_t esp_event_loop_create_default(void);
esp_netif_t *esp_netif_create_default_wifi_sta(void);
esp_netif_t *esp_netif_create_default_wifi_ap(void);
void esp_netif_destroy_default_wifi(void *);
esp_err_t esp_wifi_init(const wifi_init_config_t *);
esp_err_t esp_wifi_set_country_code(const char *,bool);
esp_err_t esp_wifi_set_storage(int);
esp_err_t esp_event_handler_register(esp_event_base_t,int,void (*)(void *,esp_event_base_t,int32_t,void *),void *);
esp_err_t esp_event_post(esp_event_base_t,int,void *,size_t,TickType_t);
esp_err_t esp_wifi_stop(void);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_set_ps(int);
esp_err_t esp_wifi_set_mode(int);
esp_err_t esp_wifi_set_config(int,const wifi_config_t *);
esp_err_t esp_wifi_connect(void);
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *);
esp_err_t esp_netif_get_ip_info(esp_netif_t *,esp_netif_ip_info_t *);
esp_err_t esp_netif_set_ip_info(esp_netif_t *,const esp_netif_ip_info_t *);
esp_err_t esp_netif_dhcps_start(esp_netif_t *);
esp_err_t esp_netif_dhcps_stop(esp_netif_t *);
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *,bool);
esp_err_t esp_wifi_scan_stop(void);
esp_err_t esp_wifi_scan_get_ap_num(uint16_t *);
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *,wifi_ap_record_t *);
esp_err_t esp_wifi_clear_ap_list(void);
esp_err_t config_store_get_str(const char *,const char *,char *,size_t *);
esp_err_t event_journal_submit(int,const char *,size_t,int64_t);
void led_status_post(int);
void runtime_random_wifi_transition_begin(void);
void runtime_random_wifi_started(bool);
int64_t esp_timer_get_time(void);
const char *esp_err_to_name(esp_err_t);
