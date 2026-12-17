#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <errno.h>
#include "erp_https.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "freertos/semphr.h"
#include "lwip/dns.h"
#include "esp_transport_ssl.h"
#include "esp_timer.h"
struct transport {bool base;void *ctx;connect_func connect,async;io_read_func read;io_func write;trans_func close,destroy;poll_func poll_read,poll_write;};
static int base_destroyed,wrapper_destroyed;
static int mode;
static int64_t clock_us;
int64_t esp_timer_get_time(void){return clock_us;}
void vTaskDelay(unsigned t){clock_us+=(int64_t)t*1000;}
esp_transport_handle_t esp_transport_init(void){return calloc(1,sizeof(struct transport));}
esp_transport_handle_t esp_transport_ssl_init(void){esp_transport_handle_t t=esp_transport_init();t->base=true;return t;}
void esp_transport_ssl_crt_bundle_attach(esp_transport_handle_t t,esp_err_t (*f)(void *)){assert(t->base && f==esp_crt_bundle_attach);}
void esp_transport_ssl_set_common_name(esp_transport_handle_t t,const char *s){assert(t->base && !strcmp(s,"candidate.example"));}
void *esp_transport_get_context_data(esp_transport_handle_t t){return t->ctx;}
esp_err_t esp_transport_set_context_data(esp_transport_handle_t t,void *p){t->ctx=p;return ESP_OK;}
esp_err_t esp_transport_set_func(esp_transport_handle_t t,connect_func c,io_read_func r,io_func w,trans_func x,poll_func pr,poll_func pw,trans_func d){t->connect=c;t->read=r;t->write=w;t->close=x;t->poll_read=pr;t->poll_write=pw;t->destroy=d;return ESP_OK;}
esp_err_t esp_transport_set_async_connect_func(esp_transport_handle_t t,connect_func a){t->async=a;return ESP_OK;}
esp_err_t esp_transport_set_default_port(esp_transport_handle_t t,int port){(void)t;assert(port==443);return ESP_OK;}
esp_err_t esp_transport_destroy(esp_transport_handle_t t){if(t->base)++base_destroyed;else ++wrapper_destroyed;if(t->destroy)t->destroy(t);free(t);return ESP_OK;}
int esp_transport_connect(esp_transport_handle_t t,const char *h,int p,int m){if(!t->base)return t->connect(t,h,p,m);assert(m>=0 && m<=20000);return 0;}
int esp_transport_connect_async(esp_transport_handle_t t,const char *h,int p,int m){if(!t->base)return t->async(t,h,p,m);assert(m>=0 && m<=20000);return 1;}
int esp_transport_read(esp_transport_handle_t t,char *b,int n,int m){if(!t->base)return t->read(t,b,n,m);assert(m>=0 && m<=20000);if(mode==17 || mode==18) {clock_us+=m*1000;return 0;} clock_us+=1000000;*b='x';return 1;}
int esp_transport_write(esp_transport_handle_t t,const char *b,int n,int m){if(!t->base)return t->write(t,b,n,m);assert(m>=0 && m<=20000);clock_us+=1000000;return n;}
int esp_transport_poll_read(esp_transport_handle_t t,int m){if(!t->base)return t->poll_read(t,m);assert(m>=0 && m<=20000);clock_us+=1000000;return 1;}
int esp_transport_poll_write(esp_transport_handle_t t,int m){if(!t->base)return t->poll_write(t,m);assert(m>=0 && m<=20000);clock_us+=1000000;return 1;}
int esp_transport_close(esp_transport_handle_t t){return t->base?0:t->close(t);}
void *esp_transport_get_error_handle(esp_transport_handle_t t){return t;}
esp_err_t esp_tls_get_and_clear_last_error(void *t,int *e,int *f){assert(((struct transport *)t)->base);*e=mode==1?-1:0;*f=mode==1?4:0;return ESP_OK;}
struct mock_client { esp_http_client_config_t config; };
static int cleanup_count;
esp_err_t esp_crt_bundle_attach(void *p){(void)p;return ESP_OK;}
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *c)
{
    assert(c->crt_bundle_attach==esp_crt_bundle_attach && c->disable_auto_redirect && c->timeout_ms==8000 && c->max_authorization_retries==-1);
    if(c->common_name){
        assert(c->transport && (c->is_async || c->method == HTTP_METHOD_GET));
        if (c->method == HTTP_METHOD_POST) assert(c->is_async);
        assert(!strcmp(c->url,"https://192.0.2.42/path") || !strcmp(c->url,"https://192.0.2.42/poll") || !strcmp(c->url,"https://192.0.2.42/result") || !strcmp(c->url,"https://192.0.2.42/api/lockers/gateway/huangpu/poll"));
        assert(!strcmp(c->common_name,"candidate.example"));
    } else assert(!strcmp(c->url,"https://candidate.example/path"));
    struct mock_client *p=malloc(sizeof *p);p->config=*c;return p;
}
esp_err_t esp_http_client_set_header(esp_http_client_handle_t p,const char *k,const char *v){assert(k && v);if(p->config.transport && !strcmp(k,"Host"))assert(!strcmp(v,"candidate.example"));return ESP_OK;}
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t p,const char *j,int n){(void)p;assert((int)strlen(j)==n);return ESP_OK;}
esp_err_t esp_http_client_perform(esp_http_client_handle_t p)
{
    esp_http_client_event_t e={.user_data=p->config.user_data};
    if(mode==9){clock_us+=5000000;return ESP_ERR_HTTP_EAGAIN;}
    if(mode>=10){
        /* Simulate SDK's INTERNAL continuous header/body loops: owner perform
         * never yields EAGAIN. Only the real decorator can stop this loop. */
        char b;int ret=1;
        if(mode==17) {clock_us+=3000000;assert(esp_transport_connect(p->config.transport,"192.0.2.42",443,8000)==0);}
        if(mode==11){e.event_id=HTTP_EVENT_ON_CONNECTED;p->config.event_handler(&e);}
        while(ret>=0){
            if(mode==15){clock_us+=1000000;ret=esp_transport_connect(p->config.transport,"192.0.2.42",443,-1);}
            else if(mode==16){clock_us+=1000000;ret=esp_transport_connect_async(p->config.transport,"192.0.2.42",443,-1);}
            else if(mode==12)ret=esp_transport_write(p->config.transport,"x",1,-1);
            else if(mode==13)ret=esp_transport_poll_read(p->config.transport,-1);
            else if(mode==14)ret=esp_transport_poll_write(p->config.transport,-1);
            else ret=esp_transport_read(p->config.transport,&b,1,-1);
        }
        assert(errno==ETIMEDOUT);return ESP_FAIL;
    }
    if(mode==1 || mode==2)return ESP_FAIL;
    if(mode!=3){e.event_id=HTTP_EVENT_ON_CONNECTED;p->config.event_handler(&e);}
    char nul[]={'a',0,'b'};
    e.event_id=HTTP_EVENT_ON_DATA;e.data=mode==4?(void *)nul:(void *)"{}";e.data_len=mode==4?3:2;
    p->config.event_handler(&e);
    if(mode==5){e.data="123456789";e.data_len=9;p->config.event_handler(&e);}
    return ESP_OK;
}
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t p){(void)p;return mode!=6;}
int esp_http_client_get_status_code(esp_http_client_handle_t p){(void)p;return mode==7?302:mode==8?401:200;}
esp_err_t esp_http_client_get_and_clear_last_tls_error(esp_http_client_handle_t p,int *e,int *f){(void)p;*e=*f=0;return ESP_OK;}
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t p){++cleanup_count;if(p->config.transport)esp_transport_close(p->config.transport);free(p);return ESP_OK;}
struct mock_sem {pthread_mutex_t mutex;pthread_cond_t cv;int ready;};
SemaphoreHandle_t xSemaphoreCreateBinary(void){SemaphoreHandle_t s=calloc(1,sizeof *s);pthread_mutex_init(&s->mutex,NULL);pthread_cond_init(&s->cv,NULL);return s;}
int xSemaphoreGive(SemaphoreHandle_t s){pthread_mutex_lock(&s->mutex);s->ready=1;pthread_cond_signal(&s->cv);pthread_mutex_unlock(&s->mutex);return 1;}
int xSemaphoreTake(SemaphoreHandle_t s,uint32_t ms){struct timespec t;clock_gettime(CLOCK_REALTIME,&t);t.tv_nsec+=(ms%1000)*1000000;t.tv_sec+=ms/1000+t.tv_nsec/1000000000;t.tv_nsec%=1000000000;pthread_mutex_lock(&s->mutex);while(!s->ready){if(pthread_cond_timedwait(&s->cv,&s->mutex,&t)==ETIMEDOUT){pthread_mutex_unlock(&s->mutex);return 0;}}pthread_mutex_unlock(&s->mutex);return 1;}
void vSemaphoreDelete(SemaphoreHandle_t s){pthread_mutex_destroy(&s->mutex);pthread_cond_destroy(&s->cv);free(s);}
char *ipaddr_ntoa_r(const ip_addr_t *a,char *out,int n){assert(a->addr==42);snprintf(out,(size_t)n,"192.0.2.42");return out;}
static int dns_mode;
static dns_found_callback pending_cb;
static void *pending_ctx;
int tcpip_try_callback(void (*f)(void *),void *p){if(dns_mode==3)return ERR_MEM;f(p);return ERR_OK;}
int dns_gethostbyname(const char *name,ip_addr_t *a,dns_found_callback cb,void *ctx){assert(!strcmp(name,"candidate.example"));if(dns_mode==1){pending_cb=cb;pending_ctx=ctx;return ERR_INPROGRESS;}if(dns_mode==2)return ERR_MEM;a->addr=42;return ERR_OK;}
int main(void)
{
    char r[8];int status;https_diagnostics_t d;
    for(mode=0;mode<=8;mode++){
        esp_err_t e=https_post_diagnosed("https://candidate.example/path","{}","Bearer secret",r,sizeof r,&status,&d);
        if(mode==1){assert(e!=ESP_OK && d.certificate_flags==4 && !d.connected);}
        else if(mode==2){assert(e!=ESP_OK && !d.connected && !d.certificate_flags);}
        else if(mode==3){assert(e==ESP_OK && !d.connected);}
        else if(mode==4 || mode==6){assert(e==ESP_ERR_INVALID_RESPONSE);}
        else if(mode==5){assert(e==ESP_ERR_INVALID_SIZE);}
        else assert(e==ESP_OK && d.connected);
        if(mode==7)assert(status==302);
        if(mode==8)assert(status==401);
    }
    assert(cleanup_count==9);
    mode=0;assert(https_post("https://candidate.example/path","{}","Bearer old",r,sizeof r,&status)==ESP_OK);
    dns_mode=2;assert(https_post_diagnosed("https://candidate.example/path","{}","Bearer secret",r,sizeof r,&status,&d)!=ESP_OK && d.dns_error!=ESP_OK && !d.connected);assert(cleanup_count==10);
    dns_mode=0;
    for(mode=9;mode<=16;mode++){
        clock_us=0;int base_before=base_destroyed,wrapper_before=wrapper_destroyed,clean_before=cleanup_count;
        assert(https_post_diagnosed("https://candidate.example/path","{}","Bearer secret",r,sizeof r,&status,&d)==ESP_ERR_TIMEOUT);
        assert(clock_us>=20000000 && clock_us<=20010000);
        assert(base_destroyed==base_before+1 && wrapper_destroyed==wrapper_before+1 && cleanup_count==clean_before+1);
    }
    for(dns_mode=0;dns_mode<4;dns_mode++){
        esp_err_t e=https_dns_probe("candidate.example",1);
        if(dns_mode==0)assert(e==ESP_OK);
        else if(dns_mode==1){assert(e==ESP_ERR_TIMEOUT);ip_addr_t a={42};pending_cb("candidate.example",&a,pending_ctx);}
        else assert(e!=ESP_OK);
    }
    /* Repeated timeout generations: old replies never signal a new context. */
    dns_mode=1;
    for(unsigned i=0;i<1000;i++){
        assert(https_dns_probe("candidate.example",1)==ESP_ERR_TIMEOUT);
        dns_found_callback old_cb=pending_cb;void *old_ctx=pending_ctx;
        dns_mode=0;assert(https_dns_probe("candidate.example",1)==ESP_OK);dns_mode=1;
        old_cb("candidate.example",NULL,old_ctx);
    }
    puts("provision HTTPS/DNS production C + ASan/UBSan: PASS (observed connection, cert diagnostics, error/NUL/oversized bodies, no redirects, EAGAIN + continuous header/body/write/poll/connect 20s deadlines, exact cleanup, late DNS lifetimes x1000)");return 0;
}
