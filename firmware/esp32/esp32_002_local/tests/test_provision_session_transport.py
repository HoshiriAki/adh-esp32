#!/usr/bin/env python3
"""Compile REAL erp_https.c; fake only ESP-IDF HTTP/lwIP/FreeRTOS boundaries.
A late DNS callback runs after caller timeout, under ASan, to expose UAF/leaks.
"""
import os, pathlib, subprocess, sys, tempfile
ROOT=pathlib.Path(__file__).resolve().parent
headers={
'esp_transport.h':'''#pragma once
#include "esp_err.h"
typedef struct transport *esp_transport_handle_t;
typedef int (*connect_func)(esp_transport_handle_t,const char *,int,int);
typedef int (*io_read_func)(esp_transport_handle_t,char *,int,int);
typedef int (*io_func)(esp_transport_handle_t,const char *,int,int);
typedef int (*trans_func)(esp_transport_handle_t);
typedef int (*poll_func)(esp_transport_handle_t,int);
esp_transport_handle_t esp_transport_init(void);
esp_err_t esp_transport_destroy(esp_transport_handle_t);
void *esp_transport_get_context_data(esp_transport_handle_t);
esp_err_t esp_transport_set_context_data(esp_transport_handle_t,void *);
esp_err_t esp_transport_set_func(esp_transport_handle_t,connect_func,io_read_func,io_func,trans_func,poll_func,poll_func,trans_func);
esp_err_t esp_transport_set_async_connect_func(esp_transport_handle_t,connect_func);
esp_err_t esp_transport_set_default_port(esp_transport_handle_t,int);
int esp_transport_connect(esp_transport_handle_t,const char *,int,int);
int esp_transport_connect_async(esp_transport_handle_t,const char *,int,int);
int esp_transport_read(esp_transport_handle_t,char *,int,int);
int esp_transport_write(esp_transport_handle_t,const char *,int,int);
int esp_transport_poll_read(esp_transport_handle_t,int);
int esp_transport_poll_write(esp_transport_handle_t,int);
int esp_transport_close(esp_transport_handle_t);
void *esp_transport_get_error_handle(esp_transport_handle_t);
''',
'esp_transport_ssl.h':'''#pragma once
#include "esp_transport.h"
esp_transport_handle_t esp_transport_ssl_init(void);
void esp_transport_ssl_crt_bundle_attach(esp_transport_handle_t,esp_err_t (*)(void *));
void esp_transport_ssl_set_common_name(esp_transport_handle_t,const char *);
esp_err_t esp_tls_get_and_clear_last_error(void *,int *,int *);
''',
'freertos/task.h':'''#pragma once
void vTaskDelay(unsigned ticks);
''',
'esp_crt_bundle.h':'''#pragma once
#include "esp_err.h"
esp_err_t esp_crt_bundle_attach(void *);
''',
'esp_http_client.h':'''#pragma once
#include <stdbool.h>
#include "esp_err.h"
typedef struct mock_client *esp_http_client_handle_t;
typedef struct { int event_id; void *user_data; void *data; int data_len; } esp_http_client_event_t;
#define ESP_ERR_HTTP_EAGAIN 0x7007\ntypedef struct {const char *url; const char *common_name; struct transport *transport; bool is_async; int method; esp_err_t (*crt_bundle_attach)(void *); int timeout_ms; bool disable_auto_redirect; int max_authorization_retries; esp_err_t (*event_handler)(esp_http_client_event_t *); void *user_data;} esp_http_client_config_t;
enum {HTTP_EVENT_ON_CONNECTED, HTTP_EVENT_ON_DATA,HTTP_EVENT_ERROR,HTTP_METHOD_POST,HTTP_METHOD_GET};
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t,const char *,const char *);
esp_err_t esp_http_client_set_url(esp_http_client_handle_t,const char *);
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t,const char *,int);
esp_err_t esp_http_client_perform(esp_http_client_handle_t);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t);
int esp_http_client_get_status_code(esp_http_client_handle_t);
esp_err_t esp_http_client_get_and_clear_last_tls_error(esp_http_client_handle_t,int *,int *);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t);
esp_err_t esp_http_client_close(esp_http_client_handle_t);
esp_err_t esp_http_client_open(esp_http_client_handle_t,int);
int esp_http_client_fetch_headers(esp_http_client_handle_t);
int esp_http_client_read(esp_http_client_handle_t,char *,int);
''',
'freertos/FreeRTOS.h':'''#pragma once
#include <pthread.h>
#include <stdint.h>
typedef pthread_mutex_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
#define portENTER_CRITICAL(p) pthread_mutex_lock(p)
#define portEXIT_CRITICAL(p) pthread_mutex_unlock(p)
#define pdTRUE 1
#define pdMS_TO_TICKS(x) (x)
''',
'freertos/semphr.h':'''#pragma once
#include "FreeRTOS.h"
typedef struct mock_sem *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateBinary(void);
int xSemaphoreTake(SemaphoreHandle_t,uint32_t);
int xSemaphoreGive(SemaphoreHandle_t);
void vSemaphoreDelete(SemaphoreHandle_t);
''',
'lwip/dns.h':'''#pragma once
#include <stdint.h>
typedef int err_t;
typedef struct { uint32_t addr; } ip_addr_t;\nchar *ipaddr_ntoa_r(const ip_addr_t *,char *,int);
#define ip_addr_isany(p) (!(p)->addr)
#define ERR_OK 0
#define ERR_INPROGRESS -5
#define ERR_MEM -1
typedef void (*dns_found_callback)(const char *, const ip_addr_t *, void *);
err_t dns_gethostbyname(const char *,ip_addr_t *,dns_found_callback,void *);
''',
'lwip/tcpip.h':'''#pragma once
#include "dns.h"
err_t tcpip_try_callback(void (*)(void *),void *);
'''}
with tempfile.TemporaryDirectory(prefix='provision-http-') as tmp:
    out=pathlib.Path(tmp)
    for name,text in headers.items():
        p=out/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text(text)
    cmd=[os.environ.get('CC','cc'),'-DCONFIG_ESP_HTTP_CLIENT_ENABLE_CUSTOM_TRANSPORT=1','-std=c11','-Wall','-Wextra','-Werror','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-fno-pie','-no-pie','-ffunction-sections','-fdata-sections',f'-I{out}',f'-I{ROOT / "network_stubs"}',f'-I{ROOT.parent / "main"}',str(ROOT/'test_provision_session_transport.c'),str(ROOT.parent/'main/erp_https.c'),'-pthread','-Wl,--gc-sections','-o',str(out/'test')]
    if sys.platform == 'darwin':
        cmd = [flag for flag in cmd if flag not in ('-fno-pie', '-no-pie', '-Wl,--gc-sections')]
        cmd += ['-Wl,-dead_strip', '-Wno-deprecated-declarations']
    subprocess.run(cmd,check=True)
    subprocess.run([str(out/'test')],check=True,env={**os.environ,'ASAN_OPTIONS':f'detect_leaks={int(sys.platform != "darwin")}:halt_on_error=1'})
