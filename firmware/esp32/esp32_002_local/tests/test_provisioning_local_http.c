/* Executes verbatim production lifecycle+worker bodies, not full integration. */
#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "controller_boundary.h"
#include "local_http_policy.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#define ESP_LOGW(...) ((void)0)
typedef void *httpd_handle_t;
typedef struct { int fd; httpd_handle_t handle; int method; } httpd_req_t;
typedef struct { httpd_req_t *request;uint32_t id;uint8_t row,column;local_http_lease_t lease; } open_job_t;
typedef struct { unsigned stack_size,max_open_sockets,max_uri_handlers,recv_wait_timeout,send_wait_timeout;bool lru_purge_enable; esp_err_t (*open_fn)(httpd_handle_t,int); } httpd_config_t;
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
int shutdown(int fd,int how) { assert(fd==7&&how==SHUT_RDWR);event("shutdown");return 0; }
static esp_err_t httpd_req_async_handler_complete(httpd_req_t *r) { assert(r&&open_slot->count==0);completes++;event("async_complete");return ESP_OK; }
static esp_err_t (*admission)(httpd_handle_t,int);
static esp_err_t httpd_start(httpd_handle_t *out,const httpd_config_t *config) { assert(config->stack_size==6144&&config->max_uri_handlers==3);assert((config->open_fn!=NULL)==(CONFIG_CAB_ETHERNET_W5500!=0));admission=config->open_fn;if(start_error)return start_error;*out=(void *)2;event("http_start");return ESP_OK; }
static esp_err_t httpd_register_uri_handler(httpd_handle_t handle,const httpd_uri_t *route) { assert(handle&&route->handler);return route_error; }
static esp_err_t httpd_stop(httpd_handle_t handle) { assert(handle);stops++;event("http_stop");if(joining){assert(open_slot->count==0);assert(xSemaphoreTake(open_slot,0)==pdFALSE);assert(completes==runs&&runs==1);}return stop_error; }
/* SDK boundary fakes: no real socket/listener/HTTP parser is used. */
typedef struct { int id; } esp_netif_t;
typedef struct { struct { uint32_t addr; } ip,netmask,gw; } esp_netif_ip_info_t;
static esp_netif_t sta;
static esp_netif_ip_info_t sta_ip;
static uint32_t live_epoch=7,local_address,peer_address;
static int bind_fail,bind_calls,address_fail,interface_fail,epoch_on_bind,header_reads,token_reads,fail_ctx_alloc;
static bool ipv6,mapped;
static void *session_context;
static void (*context_free)(void *);
static const char *host_header="192.168.1.2",*origin_header="http://192.168.1.2",*fetch_header="same-origin";
static const char *auth_header="Bearer 0123456789abcdef0123456789abcdef",*renew_header;
static const char *last_error;
static int64_t now_us;
uint32_t wifi_link_session(void) { return live_epoch; }
bool wifi_link_get_ip(char *out,size_t size) { if(!live_epoch)return false;snprintf(out,size,"192.168.1.2");return true; }
esp_err_t wifi_link_get_ifname(char *out,size_t size) { assert(size>=6);if(interface_fail)return ESP_FAIL;strcpy(out,"st1");return ESP_OK; }
esp_netif_t *esp_netif_get_handle_from_ifkey(const char *key) { assert(!strcmp(key,"WIFI_STA_DEF"));return &sta; }
esp_err_t esp_netif_get_ip_info(esp_netif_t *n,esp_netif_ip_info_t *out) { assert(n==&sta);*out=sta_ip;return ESP_OK; }
static int socket_address(struct sockaddr *out,socklen_t *size,uint32_t value)
{
    if(address_fail)return -1;
    if(ipv6){assert(*size>=sizeof(struct sockaddr_in6));struct sockaddr_in6 a={.sin6_family=AF_INET6};if(mapped){a.sin6_addr.s6_addr[10]=a.sin6_addr.s6_addr[11]=0xff;memcpy(a.sin6_addr.s6_addr+12,&value,4);}memcpy(out,&a,sizeof a);*size=sizeof a;}
    else {assert(*size>=sizeof(struct sockaddr_in));struct sockaddr_in a={.sin_family=AF_INET,.sin_addr.s_addr=value};memcpy(out,&a,sizeof a);*size=sizeof a;}
    return 0;
}
int getsockname(int fd,struct sockaddr *out,socklen_t *n) { assert(fd==7);return socket_address(out,n,local_address); }
int getpeername(int fd,struct sockaddr *out,socklen_t *n) { assert(fd==7);return socket_address(out,n,peer_address); }
int setsockopt(int fd,int level,int option,const void *value,socklen_t n) { assert(fd==7&&level==SOL_SOCKET&&option==SO_BINDTODEVICE&&n==sizeof(struct ifreq));assert(!strcmp(((const struct ifreq *)value)->ifr_name,"st1"));++bind_calls;if(epoch_on_bind)++live_epoch;return bind_fail?-1:0; }
void httpd_sess_set_ctx(httpd_handle_t h,int fd,void *ctx,void (*free_fn)(void *)) { assert(h&&fd==7&&!session_context);session_context=ctx;context_free=free_fn; }
void *httpd_sess_get_ctx(httpd_handle_t h,int fd) { assert(h&&fd==7);return session_context; }
static void close_session(void) { if(session_context){assert(context_free);context_free(session_context);session_context=NULL;context_free=NULL;} }
void *lab_malloc(size_t n) { if(fail_ctx_alloc)return NULL;return malloc(n); }
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r,const char *key,char *out,size_t n) { assert(r);++header_reads;const char *v=NULL;if(!strcmp(key,"Host"))v=host_header;else if(!strcmp(key,"Origin"))v=origin_header;else if(!strcmp(key,"Sec-Fetch-Site"))v=fetch_header;else if(!strcmp(key,"Authorization")){++token_reads;v=auth_header;}else if(!strcmp(key,"X-Maintenance-Session"))v=renew_header;else assert(false);if(!v)return ESP_ERR_NOT_FOUND;if(strlen(v)>=n)return ESP_ERR_INVALID_SIZE;strcpy(out,v);return ESP_OK; }
int64_t esp_timer_get_time(void) { return now_us; }
static esp_err_t request_error(httpd_req_t *r,uint32_t id,const char *status,const char *result) { assert(r&&id&&status);last_error=result;return ESP_FAIL; }
#define malloc lab_malloc
#include "local_http_lifecycle.c"
#undef malloc
static const char *token="0123456789abcdef0123456789abcdef";
static void cleanup(void) { if(open_jobs)vQueueDelete(open_jobs);if(open_slot)vSemaphoreDelete(open_slot);open_jobs=NULL;open_slot=NULL;open_worker_handle=NULL;server=NULL;assert(!allocations); }
static void reset(void) { cleanup();alloc_attempt=fail_alloc=task_calls=fail_task=stop_error=start_error=route_error=runs=completes=stops=0;timeout=drain_on_take=queued=joining=false;trace[0]=0;memset(maintenance_token,0,sizeof maintenance_token);memset(&maintenance_lease,0,sizeof maintenance_lease); }
static void zeroed(const void *p,size_t n) { const unsigned char *s=p;while(n--)assert(!*s++); }
static void admission_tests(void)
{
    httpd_req_t request={.fd=7,.handle=(void *)2,.method=HTTP_GET};char ip[INET_ADDRSTRLEN];esp_err_t reply;
    assert(local_http_start(token)==ESP_OK);
    sta_ip.ip.addr=htonl(0xc0a80102);sta_ip.netmask.addr=htonl(0xffffff00);local_address=sta_ip.ip.addr;peer_address=htonl(0xc0a80109);
#if CONFIG_CAB_ETHERNET_W5500
    assert(admission);header_reads=token_reads=0;
    local_address=htonl(0x0a000002);assert(admission(server,7)!=ESP_OK&&!bind_calls&&!session_context&&!header_reads&&!token_reads);local_address=sta_ip.ip.addr;
    peer_address=htonl(0x0a000009);assert(admission(server,7)!=ESP_OK&&!bind_calls&&!session_context);peer_address=htonl(0xc0a80109);
    address_fail=1;assert(admission(server,7)!=ESP_OK&&!session_context);address_fail=0;
    interface_fail=1;assert(admission(server,7)!=ESP_OK&&!session_context);interface_fail=0;
    bind_fail=1;assert(admission(server,7)!=ESP_OK&&!session_context);bind_fail=0;
    epoch_on_bind=1;assert(admission(server,7)!=ESP_OK&&!session_context);epoch_on_bind=0;
    fail_ctx_alloc=1;assert(admission(server,7)==ESP_ERR_NO_MEM&&!session_context);fail_ctx_alloc=0;
    live_epoch=0;assert(admission(server,7)!=ESP_OK&&!session_context);live_epoch=7;
    assert(!header_reads&&!token_reads);
    assert(admission(server,7)==ESP_OK&&session_context&&*(uint32_t *)session_context==live_epoch);
#else
    assert(!admission); /* Existing CONFIG off listener behavior is unchanged. */
#endif
    assert(check_request(&request,1,false,ip,&reply));
    assert(check_request(&request,2,true,ip,&reply));
    auth_header="Bearer wrong";assert(!check_request(&request,3,true,ip,&reply)&&!strcmp(last_error,"unauthorized"));auth_header="Bearer 0123456789abcdef0123456789abcdef";
    int before=token_reads;host_header="10.0.0.2";assert(!check_request(&request,4,true,ip,&reply)&&!strcmp(last_error,"origin_not_allowed")&&token_reads==before);host_header="192.168.1.2";
    origin_header="http://evil.example";assert(!check_request(&request,5,true,ip,&reply));origin_header="http://192.168.1.2";
    fetch_header="cross-site";assert(!check_request(&request,6,true,ip,&reply));fetch_header="same-origin";
    peer_address=htonl(0x0a000009);assert(!check_request(&request,7,true,ip,&reply));peer_address=htonl(0xc0a80109);
    local_address=htonl(0x0a000002);assert(!check_request(&request,8,true,ip,&reply));local_address=sta_ip.ip.addr;
    ipv6=true;mapped=true;assert(check_request(&request,9,false,ip,&reply));mapped=false;assert(!check_request(&request,10,false,ip,&reply));ipv6=false;
    now_us=LOCAL_LEASE_US+1;assert(!check_request(&request,11,true,ip,&reply)&&!strcmp(last_error,"session_expired"));renew_header="start";assert(check_request(&request,12,true,ip,&reply));renew_header=NULL;
#if CONFIG_CAB_ETHERNET_W5500
    before=header_reads;++live_epoch;assert(!check_request(&request,13,true,ip,&reply)&&!strcmp(last_error,"wifi_offline")&&header_reads==before);close_session();
    assert(admission(server,7)==ESP_OK);assert(check_request(&request,14,false,ip,&reply));
#endif
    live_epoch=0;assert(!check_request(&request,15,true,ip,&reply)&&!strcmp(last_error,"wifi_offline"));live_epoch=7;
    close_session();assert(local_http_stop()==ESP_OK);
    printf("PASS real C fd/request guards W5500=%d: accepted STA address/subnet/bind/epoch, original origin/token/lease and lifecycle retained (ANY listener; not parser/SYN isolation)\n",CONFIG_CAB_ETHERNET_W5500);
}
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
    admission_tests();cleanup();puts("PASS verbatim local_http lifecycle: async drain/admission held/stop ordering/timeouts/one worker/partial-start cleanup (NOT full integration)");return 0;
}
