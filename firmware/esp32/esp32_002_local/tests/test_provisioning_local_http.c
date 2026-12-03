/* Executes verbatim production lifecycle+worker bodies, not full integration. */
#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "controller_boundary.h"
#define LOCAL_TOKEN_MAX 64
#define ESP_LOGW(...) ((void)0)
#define SHUT_RDWR 2
typedef void *httpd_handle_t;
typedef struct { int fd; } httpd_req_t;
typedef struct { uint32_t generation; int64_t expires_us; } local_http_lease_t;
typedef struct { httpd_req_t *request;uint32_t id;uint8_t row,column;local_http_lease_t lease; } open_job_t;
typedef struct { unsigned stack_size,max_open_sockets,max_uri_handlers,recv_wait_timeout,send_wait_timeout;bool lru_purge_enable; } httpd_config_t;
typedef struct { const char *uri;int method;esp_err_t (*handler)(httpd_req_t *); } httpd_uri_t;
#define HTTPD_DEFAULT_CONFIG() ((httpd_config_t){0})
#define HTTP_GET 0
#define HTTP_POST 1
static esp_err_t page_get(httpd_req_t *r) { (void)r;return ESP_OK; }
static esp_err_t status_get(httpd_req_t *r) { (void)r;return ESP_OK; }
static esp_err_t open_post(httpd_req_t *r) { (void)r;return ESP_OK; }
static char maintenance_token[LOCAL_TOKEN_MAX+1];
static local_http_lease_t maintenance_lease;
static httpd_handle_t server;
static QueueHandle_t open_jobs;
static SemaphoreHandle_t open_slot;
static TaskHandle_t open_worker_handle;
static int allocations,alloc_attempt,fail_alloc,task_calls,fail_task,stop_error,start_error,route_error;
static int runs,completes,stops;
static bool drain_on_take,timeout,queued,joining;
static char trace[4096];
static jmp_buf worker_return;
struct fake_sem { int count; };
struct fake_queue { int unused; };
static void open_worker(void *);
static void event(const char *s) { assert(strlen(trace)+strlen(s)+2<sizeof trace);strcat(trace,s);strcat(trace," "); }
static void *allocate(size_t n) { if(++alloc_attempt==fail_alloc)return NULL;void *p=calloc(1,n);assert(p);allocations++;return p; }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { return allocate(sizeof(struct fake_sem)); }
QueueHandle_t xQueueCreate(unsigned count,size_t n) { assert(count==1&&n==sizeof(open_job_t));return allocate(sizeof(struct fake_queue)); }
int xTaskCreate(void (*fn)(void *),const char *name,unsigned stack,void *ctx,unsigned priority,TaskHandle_t *out) { assert(fn==open_worker&&!strcmp(name,"local_open")&&stack==4096&&!ctx&&priority==4);task_calls++;if(fail_task)return pdFALSE;*out=(void *)1;return pdPASS; }
void vTaskDelete(TaskHandle_t handle) { assert(handle); }
void vQueueDelete(QueueHandle_t p) { if(p){allocations--;free(p);} }
void vSemaphoreDelete(SemaphoreHandle_t p) { if(p){allocations--;free(p);} }
int xQueueReceive(QueueHandle_t q,void *out,unsigned ticks) { assert(q==open_jobs&&ticks==portMAX_DELAY);if(queued){open_job_t job={.request=(httpd_req_t *)1,.id=42};memcpy(out,&job,sizeof job);queued=false;return pdTRUE;}longjmp(worker_return,1); }
int xSemaphoreTake(SemaphoreHandle_t sem,unsigned ticks) {
    assert(sem==open_slot);
    if(timeout){assert(ticks==10000);event("timeout");return pdFALSE;}
    if(!sem->count&&drain_on_take){assert(ticks==10000);event("wait_drain");drain_on_take=false;if(!setjmp(worker_return))open_worker(NULL);}
    if(!sem->count)return pdFALSE;
    sem->count--;event("take_slot");return pdTRUE;
}
int xSemaphoreGive(SemaphoreHandle_t sem) { assert(sem==open_slot);sem->count++;assert(sem->count==1);event("give_slot");return pdTRUE; }
static void run_open_job(const open_job_t *job) { assert(job->id==42&&open_slot->count==0);runs++;event("run_job"); }
static int httpd_req_to_sockfd(httpd_req_t *r) { assert(r);return 7; }
static int shutdown(int fd,int how) { assert(fd==7&&how==SHUT_RDWR);event("shutdown");return 0; }
static esp_err_t httpd_req_async_handler_complete(httpd_req_t *r) { assert(r&&open_slot->count==0);completes++;event("async_complete");return ESP_OK; }
static bool local_http_token_valid(const char *token) { return token&&strlen(token)==32; }
static esp_err_t httpd_start(httpd_handle_t *out,const httpd_config_t *config) { assert(config->stack_size==6144&&config->max_uri_handlers==3);if(start_error)return start_error;*out=(void *)2;event("http_start");return ESP_OK; }
static esp_err_t httpd_register_uri_handler(httpd_handle_t handle,const httpd_uri_t *route) { assert(handle&&route->handler);return route_error; }
static esp_err_t httpd_stop(httpd_handle_t handle) { assert(handle);stops++;event("http_stop");if(joining){assert(open_slot->count==0);assert(xSemaphoreTake(open_slot,0)==pdFALSE);assert(completes==runs&&runs==1);}return stop_error; }
#include "local_http_lifecycle.c"
static const char *token="0123456789abcdef0123456789abcdef";
static void cleanup(void) { if(open_jobs)vQueueDelete(open_jobs);if(open_slot)vSemaphoreDelete(open_slot);open_jobs=NULL;open_slot=NULL;open_worker_handle=NULL;server=NULL;assert(!allocations); }
static void reset(void) { cleanup();alloc_attempt=fail_alloc=task_calls=fail_task=stop_error=start_error=route_error=runs=completes=stops=0;timeout=drain_on_take=queued=joining=false;trace[0]=0;memset(maintenance_token,0,sizeof maintenance_token);memset(&maintenance_lease,0,sizeof maintenance_lease); }
static void zeroed(const void *p,size_t n) { const unsigned char *s=p;while(n--)assert(!*s++); }
int main(void) {
    reset();assert(local_http_stop()==ESP_OK);assert(!stops);assert(local_http_start("bad")==ESP_ERR_INVALID_ARG);assert(!allocations);
    assert(local_http_start(token)==ESP_OK);assert(task_calls==1&&allocations==2);assert(local_http_start(token)==ESP_ERR_INVALID_STATE);
    open_slot->count=0;queued=drain_on_take=joining=true;maintenance_lease.expires_us=1000;trace[0]=0;
    assert(local_http_stop()==ESP_OK);assert(!server&&open_slot->count==1);assert(strstr(trace,"wait_drain run_job shutdown async_complete give_slot take_slot http_stop give_slot"));zeroed(maintenance_token,sizeof maintenance_token);zeroed(&maintenance_lease,sizeof maintenance_lease);
    joining=false;
    for(int i=0;i<20;i++){assert(local_http_start(token)==ESP_OK);assert(local_http_stop()==ESP_OK);assert(task_calls==1&&allocations==2);}
    assert(local_http_start(token)==ESP_OK);timeout=true;assert(local_http_stop()==ESP_ERR_TIMEOUT);assert(server&&!strcmp(maintenance_token,token));timeout=false;
    stop_error=ESP_FAIL;assert(local_http_stop()==ESP_FAIL);assert(server&&open_slot->count==1&&!strcmp(maintenance_token,token));stop_error=0;assert(local_http_stop()==ESP_OK);
    for(int fail=1;fail<=4;fail++){reset();fail_alloc=fail<=2?fail:0;fail_task=fail==3;start_error=fail==4?ESP_FAIL:0;assert(local_http_start(token)!=ESP_OK);assert(!open_worker_handle&&!open_jobs&&!open_slot&&!server&&!allocations);zeroed(maintenance_token,sizeof maintenance_token);}
    reset();route_error=ESP_FAIL;assert(local_http_start(token)==ESP_FAIL);assert(!allocations&&stops==1);
    reset();assert(local_http_start(token)==ESP_OK);assert(local_http_stop()==ESP_OK);start_error=ESP_FAIL;assert(local_http_start(token)==ESP_FAIL);assert(allocations==2&&task_calls==1);start_error=0;assert(local_http_start(token)==ESP_OK);assert(local_http_stop()==ESP_OK);
    cleanup();puts("PASS verbatim local_http lifecycle: async drain/admission held/stop ordering/timeouts/one worker/partial-start cleanup (NOT full integration)");return 0;
}
