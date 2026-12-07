#include "ml307_tls.h"
#include "ml307_at.h"
#include "network_manager.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <limits.h>
#include <time.h>
#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif
#include "esp_crt_bundle.h"
#include "runtime_random.h"
#include "esp_timer.h"
#include "mbedtls/ssl.h"
#include "mbedtls/error.h"
#if !defined(MBEDTLS_HAVE_TIME_DATE)
#error "Cellular TLS requires X.509 certificate validity date enforcement"
#endif
#define BODY_LIMIT (32u*1024u*1024u)
struct ml307_tls_stream {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    ml307_socket_t *socket;
    uint32_t generation;
    int64_t deadline, io_deadline;
    size_t remaining, total;
    bool lease, configured, chunked, eof, chunk_crlf, polling, polled;
    bool (*physical_valid)(void *);
    void *physical_context;
};
bool ml307_tls_valid(ml307_tls_stream_t *s)
{
    if (!s || !s->lease || s->socket->broken) return false;
    int64_t now=esp_timer_get_time();
    if ((s->deadline && now>=s->deadline) || (s->io_deadline && now>=s->io_deadline)) return false;
    return s->physical_valid ? s->physical_valid(s->physical_context) :
        network_manager_is_current(s->generation) && network_manager_transport()==NETWORK_CELLULAR;
}
static bool io_valid(void *ctx) { return ml307_tls_valid(ctx); }
/* Global DRBG owns RF/SARADC entropy coordination; never enable ADC here. */
static int rng(void *ctx,unsigned char *out,size_t n)
{ (void)ctx;return runtime_random_fill(out,n)==ESP_OK?0:-1; }
static int bio_write(void *ctx,const unsigned char *p,size_t n)
{
    ml307_tls_stream_t *s=ctx;
    if(!ml307_tls_valid(s))return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    int r=ml307_socket_write(s->socket,p,n);
    return r>0?r:MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}
static int bio_read(void *ctx,unsigned char *p,size_t n)
{
    ml307_tls_stream_t *s=ctx;
    if(!ml307_tls_valid(s))return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    if (s->polling) {
        /* At most one complete MIPRD per caller poll. TLS may need more than
         * 512 bytes to reconstruct a record; keep that state across WANT_READ. */
        if (s->polled) return MBEDTLS_ERR_SSL_WANT_READ;
        s->polled=true;
        int r=ml307_socket_poll(s->socket,p,n,s->io_deadline/1000);
        return r<0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : r ? r : MBEDTLS_ERR_SSL_WANT_READ;
    }
    int r=ml307_socket_read(s->socket,p,n);
    return r>0?r:MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}
static int ssl_read(ml307_tls_stream_t *s,void *p,size_t n)
{
    if(!ml307_tls_valid(s))return -1;
    int r=mbedtls_ssl_read(&s->ssl,p,n);
    if(!ml307_tls_valid(s))return -1;
    return r>0?r:-1; /* EOF before HTTP framing completion is truncation */
}
static int write_all(ml307_tls_stream_t *s,const void *p,size_t n)
{
    const unsigned char *b=p;
    while(n && ml307_tls_valid(s)) {
        int r=mbedtls_ssl_write(&s->ssl,b,n);
        if(r<=0)return -1;
        b+=r;n-=(size_t)r;
    }
    return n?-1:0;
}
static int http_line(ml307_tls_stream_t *s,char *line,size_t cap,size_t *budget)
{
    size_t n=0;bool cr=false;
    while(*budget) {
        char c;if(ssl_read(s,&c,1)!=1)return -1;
        --*budget;
        if(cr) {if(c!='\n')return -1;line[n]=0;return 0;}
        if(c=='\r'){cr=true;continue;}
        if((unsigned char)c<32 || (unsigned char)c>126 || n+1>=cap)return -1;
        line[n++]=c;
    }
    return -1;
}
static bool decimal(const char *p,size_t *out)
{
    if(!*p)return false;
    size_t n=0;
    for(;*p;p++) {if(*p<'0'||*p>'9'||n>(BODY_LIMIT-(unsigned)(*p-'0'))/10)return false;n=n*10+(unsigned)(*p-'0');}
    *out=n;return true;
}
static esp_err_t headers(ml307_tls_stream_t *s,int *status)
{
    size_t budget=4096;char line[1024];int code=0,used=0;
    if(http_line(s,line,sizeof line,&budget) || sscanf(line,"HTTP/1.1 %d%n",&code,&used)!=1 || code<200 || code>599 ||
        (line[used] && line[used]!=' '))return ESP_ERR_INVALID_RESPONSE;
    *status=code;bool length=false,transfer=false;
    for(;;) {
        if(http_line(s,line,sizeof line,&budget))return ESP_ERR_INVALID_RESPONSE;
        if(!*line)break;
        char *colon=strchr(line,':');if(!colon || colon==line)return ESP_ERR_INVALID_RESPONSE;
        *colon++=0;while(*colon==' ')colon++;
        if(!strcasecmp(line,"Content-Length")) {
            if(length || !decimal(colon,&s->remaining))return ESP_ERR_INVALID_RESPONSE;
            length=true;
        } else if(!strcasecmp(line,"Transfer-Encoding")) {
            if(transfer || strcasecmp(colon,"chunked"))return ESP_ERR_INVALID_RESPONSE;
            transfer=true;s->chunked=true;
        } else if(!strcasecmp(line,"Content-Encoding") && strcasecmp(colon,"identity"))return ESP_ERR_NOT_SUPPORTED;
    }
    if(length==transfer)return ESP_ERR_INVALID_RESPONSE; /* no ambiguous/close-delimited bodies */
    if(!s->chunked && !s->remaining)s->eof=true;
    return ESP_OK;
}
static bool safe_header(const char *s)
{
    if(!s)return true;
    if(strlen(s)>512)return false;
    for(;*s;s++)if((unsigned char)*s<32 || (unsigned char)*s>126)return false;
    return true;
}
static esp_err_t open_authenticated(const char *host,bool (*physical_valid)(void *),void *context,
                                    uint32_t pinned_generation,ml307_tls_stream_t **out)
{
    /* No insecure bootstrap when disconnected clock has not been provisioned or
     * synchronized. X.509 then enforces both notBefore and notAfter. */
    if(time(NULL)<1735689600){
#ifdef ESP_PLATFORM
        ESP_LOGW("ml307_tls","TLS waiting for valid clock");
#endif
        return ESP_ERR_INVALID_STATE;
    }
    ml307_tls_stream_t *s=calloc(1,sizeof *s);if(!s)return ESP_ERR_NO_MEM;
    mbedtls_ssl_init(&s->ssl);mbedtls_ssl_config_init(&s->config);
    if (!physical_valid) s->generation=pinned_generation ? pinned_generation : network_manager_generation();
    s->physical_valid=physical_valid;s->physical_context=context;s->deadline=esp_timer_get_time()+60000000;
    const char *stage="AT lease";
    esp_err_t e=ml307_at_acquire(&s->socket);
    if(e!=ESP_OK)goto bad;
    s->lease=true;s->socket->io.ctx=s;s->socket->io.valid=io_valid;
    stage="TCP open";
    if(ml307_socket_open(s->socket,host,443)){e=ESP_FAIL;goto bad;}
    stage="TLS setup";
    if(mbedtls_ssl_config_defaults(&s->config,MBEDTLS_SSL_IS_CLIENT,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT)) {e=ESP_FAIL;goto bad;}
    mbedtls_ssl_conf_authmode(&s->config,MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_rng(&s->config,rng,NULL);
    e=esp_crt_bundle_attach(&s->config);if(e!=ESP_OK)goto bad;
    s->configured=true;
    if(mbedtls_ssl_setup(&s->ssl,&s->config) || mbedtls_ssl_set_hostname(&s->ssl,host)){e=ESP_FAIL;goto bad;}
    mbedtls_ssl_set_bio(&s->ssl,s,bio_write,bio_read,NULL);
    stage="TLS handshake";
    int r;
    do {r=mbedtls_ssl_handshake(&s->ssl);} while((r==MBEDTLS_ERR_SSL_WANT_READ || r==MBEDTLS_ERR_SSL_WANT_WRITE)&&ml307_tls_valid(s));
    if(r || mbedtls_ssl_get_verify_result(&s->ssl) || !ml307_tls_valid(s)){
#ifdef ESP_PLATFORM
        ESP_LOGW("ml307_tls","handshake rc=%d verify=0x%lx",r,(unsigned long)mbedtls_ssl_get_verify_result(&s->ssl));
#endif
        e=ESP_ERR_INVALID_RESPONSE;
        goto bad;
    }
    *out=s;
    return ESP_OK;
 bad:
#ifdef ESP_PLATFORM
    ESP_LOGW("ml307_tls","%s failed (%d)",stage,e);
#else
    (void)stage;
#endif
    ml307_tls_close(s);return e;
}

static esp_err_t open_http(const char *url,const char *auth,const char *json,uint32_t pinned_generation,
                           int64_t pinned_deadline,ml307_tls_stream_t **out,int *status)
{
    if(!out||!status)return ESP_ERR_INVALID_ARG;
    *out=NULL;*status=0;
    if(!url || strncmp(url,"https://",8) || strlen(url)>512 || !safe_header(auth))return ESP_ERR_INVALID_ARG;
    const char *authority=url+8,*path=strchr(authority,'/');
    size_t hostlen=path?(size_t)(path-authority):strlen(authority);
    if(!hostlen || hostlen>253)return ESP_ERR_INVALID_ARG;
    char host[254];memcpy(host,authority,hostlen);host[hostlen]=0;
    for(const char *p=host;*p;p++)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='.'||*p=='-'))return ESP_ERR_INVALID_ARG;
    for(const char *p=url;*p;p++)if((unsigned char)*p<33||(unsigned char)*p>126||*p=='#'||*p=='\\')return ESP_ERR_INVALID_ARG;
    ml307_tls_stream_t *s=NULL;
    if(pinned_generation && (!network_manager_is_current(pinned_generation) ||
                             esp_timer_get_time()>=pinned_deadline))return ESP_ERR_INVALID_STATE;
    esp_err_t e=open_authenticated(host,NULL,NULL,pinned_generation,&s);
    if(e!=ESP_OK)return e;
    if(pinned_generation && s->deadline>pinned_deadline)s->deadline=pinned_deadline;
    const char *stage="HTTP validation";
    char request[1600];size_t body=json?strlen(json):0;
    if(body>65536){e=ESP_ERR_INVALID_SIZE;goto bad;}
    int n=snprintf(request,sizeof request,"%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nAccept-Encoding: identity\r\n%s%s%s%sContent-Length: %u\r\n\r\n",
        json?"POST":"GET",path?path:"/",host,json?"Content-Type: application/json\r\n":"",auth&&*auth?"Authorization: ":"",auth&&*auth?auth:"",auth&&*auth?"\r\n":"",(unsigned)body);
    if(n<0 || n>=(int)sizeof request){e=ESP_ERR_INVALID_SIZE;goto bad;}
    stage="HTTP write";
    if(write_all(s,request,(size_t)n) || (body && write_all(s,json,body))){e=ESP_FAIL;goto bad;}
    stage="HTTP headers";
    e=headers(s,status);if(e!=ESP_OK)goto bad;
    /* Redirect status is returned, never followed; no credentials replay. */
    if(!json)s->deadline=pinned_generation ? pinned_deadline : esp_timer_get_time()+1200000000LL;
    *out=s;return ESP_OK;
 bad:
#ifdef ESP_PLATFORM
    ESP_LOGW("ml307_tls","%s failed (%d)",stage,e);
#else
    (void)stage;
#endif
    ml307_tls_close(s);return e;
}
esp_err_t ml307_tls_open(const char *url,const char *auth,const char *json,ml307_tls_stream_t **out,int *status)
{ return open_http(url,auth,json,0,0,out,status); }

esp_err_t ml307_tls_open_pinned(const char *url,const char *auth,uint32_t generation,
                               int64_t deadline_us,ml307_tls_stream_t **out,int *status)
{
    if (!generation || !auth || !*auth || deadline_us<=0) return ESP_ERR_INVALID_ARG;
    return open_http(url,auth,NULL,generation,deadline_us,out,status);
}

esp_err_t ml307_tls_stream_open(const char *hostname,bool (*physical_valid)(void *),void *context,
                                ml307_tls_stream_t **out)
{
    if (!out) return ESP_ERR_INVALID_ARG;
    *out=NULL;
    if (!hostname || !physical_valid) return ESP_ERR_INVALID_ARG;
    if (!physical_valid(context)) return ESP_ERR_INVALID_STATE;
    esp_err_t e=open_authenticated(hostname,physical_valid,context,0,out);
    if (e==ESP_OK) (*out)->deadline=0; /* persistent, only operation windows */
    return e;
}
int ml307_tls_stream_read(ml307_tls_stream_t *s,void *buffer,size_t size,int64_t deadline)
{
    if (!s || !s->physical_valid || !buffer || !size || !ml307_tls_valid(s)) return -1;
    if (deadline-esp_timer_get_time()<50000) return 0;
    s->io_deadline=deadline;
    s->polling=true;s->polled=false;
    int r=mbedtls_ssl_read(&s->ssl,buffer,size);
    s->polling=false;s->io_deadline=0;
    if (!ml307_tls_valid(s)) return -1;
    return r==MBEDTLS_ERR_SSL_WANT_READ ? 0 : r>0 ? r : -1;
}
int ml307_tls_stream_write(ml307_tls_stream_t *s,const void *buffer,size_t size,int64_t deadline)
{
    if (!s || !s->physical_valid || !buffer || !size || !ml307_tls_valid(s) || esp_timer_get_time()>=deadline) return -1;
    s->io_deadline=deadline;
    int r=mbedtls_ssl_write(&s->ssl,buffer,size);
    bool success=r>0 && ml307_tls_valid(s);
    s->io_deadline=0;
    return success ? r : -1;
}
int ml307_tls_read(ml307_tls_stream_t *s,void *buffer,size_t size)
{
    if(!buffer||!size||!ml307_tls_valid(s))return -1;
    if(s->eof)return 0;
    if(s->chunked && !s->remaining) {
        char line[128];size_t budget=1024;
        if(s->chunk_crlf && (http_line(s,line,sizeof line,&budget)||*line))return -1;
        if(http_line(s,line,sizeof line,&budget))return -1;
        if(!*line)return -1;
        size_t n=0;
        for(char *p=line;*p;p++) {
            unsigned d=*p>='0'&&*p<='9'?(unsigned)(*p-'0'):*p>='a'&&*p<='f'?(unsigned)(*p-'a'+10):*p>='A'&&*p<='F'?(unsigned)(*p-'A'+10):16;
            if(d>15 || n>(BODY_LIMIT-d)/16)return -1;
            n=n*16+d;
        }
        if(n>BODY_LIMIT-s->total)return -1;
        s->remaining=n;
        if(!n) {
            /* Bounded trailers; never interpreted as authorization or framing. */
            do {if(http_line(s,line,sizeof line,&budget))return -1;}while(*line);
            s->eof=true;return 0;
        }
    }
    if(size>s->remaining)size=s->remaining;
    if(size>INT_MAX)size=INT_MAX;
    int n=ssl_read(s,buffer,size);if(n<=0)return -1;
    s->remaining-=(size_t)n;s->total+=(size_t)n;
    if(!s->remaining){if(s->chunked)s->chunk_crlf=true;else s->eof=true;}
    return n;
}
void ml307_tls_close(ml307_tls_stream_t *s)
{
    if(!s)return;
    /* Do not block on close_notify; TCP instance is closed by UART lease owner. */
    mbedtls_ssl_free(&s->ssl);
    if(s->configured)esp_crt_bundle_detach(&s->config);
    mbedtls_ssl_config_free(&s->config);
    if(s->lease) {
        s->socket->io.valid=NULL;s->socket->io.ctx=NULL;
        /* The owner still holds the lease. Do not wait on a stale physical
         * fence when closing its own socket, or enter legacy's 30s close. */
        if(s->physical_valid && !s->socket->broken && s->socket->connected)
            (void)ml307_socket_close_until(s->socket,esp_timer_get_time()/1000+1500);
        ml307_at_release();
    }
    free(s);
}
esp_err_t ml307_tls_post(const char *url,const char *json,const char *auth,char *response,size_t capacity,int *status)
{
    if(!json||!response||!capacity||!status)return ESP_ERR_INVALID_ARG;
    response[0]=0;ml307_tls_stream_t *s=NULL;
    esp_err_t e=ml307_tls_open(url,auth,json,&s,status);if(e!=ESP_OK)return e;
    size_t used=0;unsigned char buf[512];int n;
    while((n=ml307_tls_read(s,buf,sizeof buf))>0) {
        if((size_t)n>=capacity-used){e=ESP_ERR_INVALID_SIZE;break;}
        if(memchr(buf,0,(size_t)n)){e=ESP_ERR_INVALID_RESPONSE;break;}
        memcpy(response+used,buf,(size_t)n);used+=(size_t)n;response[used]=0;
    }
    if(n<0)e=ESP_ERR_INVALID_RESPONSE;
    ml307_tls_close(s);
    if(e!=ESP_OK)response[0]=0;
    return e;
}
