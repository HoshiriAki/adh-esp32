/* Loopback qualification; the generated includes contain the actual ESP-IDF
 * create/handshake/export functions used by the candidate, not TLS simulations. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <time.h>
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "psa/crypto.h"
#include "esp_tls.h"
#include "erp_tls_resume.h"
#define CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS 1
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG -2
#define ESP_ERR_NO_MEM -3
#define ESP_ERR_MBEDTLS_SSL_SETUP_FAILED -4
#define ESP_ERR_MBEDTLS_CTR_DRBG_SEED_FAILED -5
#define ESP_TLS_CLIENT 1
#define ESP_TLS_SERVER 2
#define ESP_TLS_DONE 3
#define ESP_TLS_FAIL 4
#define ESP_TLS_VER_ANY 0
#define ESP_TLS_VER_TLS_1_2 1
#define ESP_TLS_VER_TLS_1_3 2
#define ESP_TLS_ERR_SSL_WANT_READ MBEDTLS_ERR_SSL_WANT_READ
#define ESP_TLS_ERR_SSL_WANT_WRITE MBEDTLS_ERR_SSL_WANT_WRITE
#define ESP_INT_EVENT_TRACKER_CAPTURE(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define mbedtls_print_error_msg(...) ((void)0)
#define esp_mbedtls_verify_certificate(...) ((void)0)

typedef int esp_err_t;
typedef int esp_tls_proto_ver_t;
typedef struct { int (*set_server_cfg)(void *, esp_tls_t *); } esp_tls_server_params_t;
typedef void esp_tls_cfg_server_t;
typedef struct {
    esp_tls_client_session_t *client_session;
    esp_tls_proto_ver_t tls_version;
    void *crt_bundle_attach, *cacert_buf;
    int use_global_ca_store;
} esp_tls_cfg_t;
struct esp_tls {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_net_context server_fd;
    int sockfd, role, conn_state;
};

static mbedtls_x509_crt ca;
static time_t wall;
static int64_t clock_us;
time_t test_wall(time_t *arg) { if (arg) *arg=wall; return wall; }
int64_t esp_timer_get_time(void) { return clock_us; }
static esp_err_t set_client_config(const char *name,size_t len,esp_tls_cfg_t *cfg,esp_tls_t *tls)
{
    (void)len; (void)cfg;
    int e = mbedtls_ssl_config_defaults(&tls->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (e) return e;
    mbedtls_ssl_conf_authmode(&tls->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&tls->conf, &ca, NULL);
    mbedtls_ssl_conf_session_tickets(&tls->conf, MBEDTLS_SSL_SESSION_TICKETS_DISABLED);
    mbedtls_ssl_conf_min_tls_version(&tls->conf,MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&tls->conf,MBEDTLS_SSL_VERSION_TLS1_2);
    return mbedtls_ssl_set_hostname(&tls->ssl,name);
}

static void esp_mbedtls_cleanup(esp_tls_t *tls)
{
    mbedtls_ssl_free(&tls->ssl);
    mbedtls_ssl_config_free(&tls->conf);
    mbedtls_ctr_drbg_free(&tls->ctr_drbg);
    mbedtls_entropy_free(&tls->entropy);
}
#include "idf_tls_functions.inc"

typedef struct { esp_tls_t *tls; esp_tls_client_session_t *session; } native_t;
static int exports, frees;
void *esp_tls_get_ssl_context(esp_tls_t *tls) { return &tls->ssl; }
esp_tls_client_session_t *esp_tls_get_client_session(esp_tls_t *tls)
{
    esp_tls_client_session_t *s=esp_mbedtls_get_client_session(tls);
    if (s) exports++;
    return s;
}
void esp_tls_free_client_session(esp_tls_client_session_t *s)
{
    if (s) frees++;
    esp_mbedtls_free_client_session(s);
}
void huangpu_tls_offer(void *native,esp_tls_client_session_t *s) { ((native_t *)native)->session=s; }
esp_tls_t *huangpu_tls_live(void *native) { return ((native_t *)native)->tls; }

static unsigned recv_calls;
static int fragment(void *ctx,unsigned char *p,size_t n)
{
    if (++recv_calls % 3 == 1) return MBEDTLS_ERR_SSL_WANT_READ;
    return mbedtls_net_recv(ctx,p,n>160?160:n);
}
static int write_all(esp_tls_t *tls,const unsigned char *data,size_t n)
{
    while(n) {
        int r=mbedtls_ssl_write(&tls->ssl,data,n);
        if(r==MBEDTLS_ERR_SSL_WANT_WRITE||r==MBEDTLS_ERR_SSL_WANT_READ){usleep(1000);continue;}
        if(r<1)return r;
        n-=(size_t)r;data+=r;
    }
    return 0;
}
static void connect_one(const char *port, unsigned gen,unsigned link,int expected_offer,int expected_ok)
{
    native_t native={0};esp_tls_t tls={.role=ESP_TLS_CLIENT}; native.tls=&tls;
    int port_num=atoi(port);
    erp_tls_resume_check("localhost",port_num,gen,link);
    assert(erp_tls_resume_offer(&native)==expected_offer);
    mbedtls_net_context fd;mbedtls_net_init(&fd);
    assert(mbedtls_net_connect(&fd,"127.0.0.1",port,MBEDTLS_NET_PROTO_TCP)==0);
    assert(mbedtls_net_set_nonblock(&fd)==0); tls.sockfd=fd.fd;
    esp_tls_cfg_t cfg={.client_session=native.session,.tls_version=ESP_TLS_VER_TLS_1_2,.crt_bundle_attach=(void*)1};
    assert(esp_create_mbedtls_handle("localhost",9,&cfg,&tls,NULL)==0);
    mbedtls_ssl_set_bio(&tls.ssl,&fd,mbedtls_net_send,fragment,NULL);
    int rc=0,wants=0;
    while(!rc&&wants<4000) {
        rc=esp_mbedtls_handshake(&tls,&cfg);
        if(!rc){wants++;usleep(1000);}
    }
    assert(wants >= (getenv("R22_REPRODUCE_IDF") && expected_offer ? 1 : 2) && ((rc==1)==expected_ok));
    erp_tls_resume_detach(&native);
    if(expected_ok){
        const char req[]="GET /fixture HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
        assert(write_all(&tls,(const unsigned char*)req,sizeof(req)-1)==0);
        unsigned char response[128]={0};int r,used=0;
        while(used<(int)sizeof(response)-1 && !strstr((char*)response,"\r\n\r\nOK")){
            r=mbedtls_ssl_read(&tls.ssl,response+used,sizeof(response)-1-used);
            if(r==MBEDTLS_ERR_SSL_WANT_READ||r==MBEDTLS_ERR_SSL_WANT_WRITE){usleep(1000);continue;}
            assert(r>0);used+=r;
        }
        assert(strstr((char*)response,"HTTP/1.1 200 OK"));
        erp_tls_resume_record(&native,expected_offer,"localhost",port_num,gen,link);
        mbedtls_ssl_close_notify(&tls.ssl);
    }else{erp_tls_resume_forget();}
    esp_mbedtls_cleanup(&tls);mbedtls_net_free(&fd);
    fprintf(stderr,"offer=%d tls_verified=%d nonblocking_WANT=%d\n",expected_offer,expected_ok,wants);
}
int main(int argc,char **argv)
{
    assert(argc==3);assert(psa_crypto_init()==PSA_SUCCESS);wall=time(NULL);
    mbedtls_x509_crt_init(&ca);assert(mbedtls_x509_crt_parse_file(&ca,argv[2])==0);
    connect_one(argv[1],1,1,0,1);   /* full */
    if (getenv("R22_REPRODUCE_IDF")) {
        connect_one(argv[1],1,1,1,0);
        assert(exports==frees); mbedtls_x509_crt_free(&ca);
        puts("PASS upstream IDF with resumption enabled fails on re-entry after WANT_READ");
        return 0;
    }
    connect_one(argv[1],1,1,1,1);   /* abbreviated */
    connect_one(argv[1],1,1,1,1);   /* server rotated, same handshake full */
    connect_one(argv[1],1,1,1,0);   /* fresh context with wrong hostname */
    connect_one(argv[1],1,1,0,1);   /* fail cleared */
    connect_one(argv[1],2,1,0,1);   /* route generation */
    connect_one(argv[1],2,2,0,1);   /* physical Ethernet session */
    clock_us+=432LL*1000000;
    connect_one(argv[1],2,2,1,1);   /* exceeds the old five-minute limit */
    clock_us+=(3600LL-432)*1000000;
    connect_one(argv[1],2,2,0,1);   /* exact original age limit, despite reuse */
    wall--;
    connect_one(argv[1],2,2,0,1);   /* RTC rollback */
    erp_tls_resume_check("localhost",atoi(argv[1])+1,2,2);
    connect_one(argv[1],2,2,0,1);   /* port changed */
    erp_tls_resume_check("new-host",atoi(argv[1]),2,2);
    connect_one(argv[1],2,2,0,1);   /* authority changed */
    erp_tls_resume_forget();
    connect_one(argv[1],2,2,0,1);   /* auth refusal handler cleared */
    erp_tls_resume_forget();assert(exports==frees);
    mbedtls_x509_crt_free(&ca);
    printf("PASS real TLS 1.2 full/resumed/full fallback/wrong-cert and cache scope; %d session allocations released\n",frees);
}
