#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_TIMEOUT 0x106
#define ESP_ERR_NOT_SUPPORTED 0x107
#define CONFIG_CAB_LOCAL_CONTROL_LAB 1
#define CONFIG_CAB_SETUP_SERIAL_CREDENTIALS 0
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define portMAX_DELAY UINT32_MAX
typedef struct fake_sem *SemaphoreHandle_t;
typedef struct fake_queue *QueueHandle_t;
typedef void *TaskHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
int xSemaphoreTake(SemaphoreHandle_t,unsigned);
int xSemaphoreGive(SemaphoreHandle_t);
void vSemaphoreDelete(SemaphoreHandle_t);
QueueHandle_t xQueueCreate(unsigned,size_t);
int xQueueSend(QueueHandle_t,const void *,unsigned);
int xQueueReceive(QueueHandle_t,void *,unsigned);
void vQueueDelete(QueueHandle_t);
int xTaskCreate(void (*)(void *),const char *,unsigned,void *,unsigned,TaskHandle_t *);
void vTaskDelete(TaskHandle_t);
void vTaskDelay(unsigned);
int64_t esp_timer_get_time(void);
#define ESP_MAC_WIFI_STA 0
esp_err_t esp_read_mac(uint8_t *,int);
void esp_restart(void);
esp_err_t runtime_random_fill(void *,size_t);
esp_err_t adh_local_maintenance_acquire(void);
void adh_local_maintenance_release(void);
void erp_worker_request_quiesce(bool);
bool erp_worker_is_quiescent(void);
esp_err_t erp_worker_pending_receipt(bool *);
void network_manager_invalidate(void);
typedef enum {LED_PROVISION_OFF,LED_PROVISION_WAIT,LED_PROVISION_TEST,LED_PROVISION_FAIL,LED_PROVISION_SUCCESS} led_provision_t;
void led_status_set_provisioning_state(led_provision_t);
esp_err_t provision_button_start(void (*)(void *),void *);
esp_err_t local_http_start(const char *);
esp_err_t local_http_stop(void);
typedef struct { int unused; } esp_sntp_config_t;
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(s) ((esp_sntp_config_t){0})
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *);
esp_err_t esp_netif_sntp_start(void);
esp_err_t esp_netif_sntp_sync_wait(unsigned);
