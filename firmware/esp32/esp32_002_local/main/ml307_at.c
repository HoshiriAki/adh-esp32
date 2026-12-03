#include "ml307_at.h"
#include <stdio.h>
#include <string.h>
void ml307_at_parse_line(ml307_status_t *s, const char *line)
{
    unsigned n, stat, rssi, ber; int used = 0;
    if (!s || !line) return;
    if (!strcmp(line, "+CPIN: READY")) s->sim_ready = true;
    else if (!strncmp(line, "+CPIN:", 6)) { s->sim_ready = false; s->registered = false; s->attached = false; }
    else if (sscanf(line, "+CEREG: %u,%u%n", &n, &stat, &used) == 2 && (line[used] == 0 || line[used] == ',')) s->registered = stat == 1 || stat == 5;
    else if (sscanf(line, "+CEREG: %u%n", &stat, &used) == 1 && line[used] == 0) s->registered = stat == 1 || stat == 5;
    else if (!strcmp(line, "+CGATT: 1")) s->attached = true;
    else if (!strcmp(line, "+CGATT: 0")) s->attached = false;
    else if (sscanf(line, "+CSQ: %u,%u%n", &rssi, &ber, &used) == 2 && !line[used] && (rssi <= 31 || rssi == 99)) s->rssi = rssi;
}
esp_err_t ml307_at_validate_apn(const char *apn)
{
    if(!apn)return ESP_ERR_INVALID_ARG;
    return *apn?ESP_ERR_NOT_SUPPORTED:ESP_OK;
}
bool ml307_at_parse_clock(const char *line,int64_t *out)
{
    if(!line||!out||strlen(line)!=29||strncmp(line,"+CCLK: \"",8)||line[28]!='\"')return false;
    const char *p=line+8;
    const unsigned positions[]={0,1,3,4,6,7,9,10,12,13,15,16,18,19};
    for(unsigned i=0;i<sizeof positions/sizeof positions[0];i++)if(p[positions[i]]<'0'||p[positions[i]]>'9')return false;
    if(p[2]!='/'||p[5]!='/'||p[8]!=','||p[11]!=':'||p[14]!=':'||(p[17]!='+'&&p[17]!='-'))return false;
    int y=(p[0]-'0')*10+p[1]-'0',m=(p[3]-'0')*10+p[4]-'0',d=(p[6]-'0')*10+p[7]-'0';
    int h=(p[9]-'0')*10+p[10]-'0',min=(p[12]-'0')*10+p[13]-'0',sec=(p[15]-'0')*10+p[16]-'0',zone=(p[18]-'0')*10+p[19]-'0';
    static const int md[]={31,28,31,30,31,30,31,31,30,31,30,31};
    if(y<25||y>37||m<1||m>12||d<1||d>md[m-1]+(m==2&&y%4==0)||h>23||min>59||sec>59||zone>96)return false;
    int64_t days=0;
    for(int year=1970;year<2000+y;year++)days+=365+(year%4==0&&(year%100!=0||year%400==0));
    for(int month=1;month<m;month++)days+=md[month-1]+(month==2&&y%4==0);
    days+=d-1;
    int64_t utc=days*86400+h*3600+min*60+sec+(p[17]=='+'?-1:1)*zone*900;
    if(utc<1735689600LL||utc>=2145916800LL)return false;
    *out=utc;return true;
}
void ml307_http_begin(ml307_http_response_t *r, unsigned instance)
{
    memset(r, 0, sizeof *r); r->instance = instance;
    r->state = instance <= 3 ? ML307_HTTP_WAIT_RECV : ML307_HTTP_FAILED;
}
esp_err_t ml307_http_feed_frame(ml307_http_response_t *r, const void *frame, unsigned length)
{
    if (!r || !frame || r->state == ML307_HTTP_FAILED || r->state == ML307_HTTP_COMPLETE) return ESP_ERR_INVALID_STATE;
    char text[1200];
    if (length >= sizeof text) goto bad;
    memcpy(text, frame, length); text[length] = 0;
    unsigned id, code, headers, total, type, unread, count; int offset = 0;
    if (sscanf(text, "+MHTTPURC: \"err\",%u,%u%n", &id, &code, &offset) == 2 && id == r->instance) goto bad;
    if (sscanf(text, "+MHTTPURC: \"recv\",%u,%u,%u,%u%n", &id, &code, &headers, &total, &offset) == 4) {
        if (id != r->instance) return ESP_OK; /* unrelated instance URC */
        if ((unsigned)offset != length || r->state != ML307_HTTP_WAIT_RECV || total > sizeof r->body || code < 100 || code > 599) goto bad;
        r->status = code; r->expected = total; r->state = total ? ML307_HTTP_READ_BODY : ML307_HTTP_WAIT_OK;
        return ESP_OK;
    }
    if (sscanf(text, "+MHTTPREAD: %u,%u,%u,%u,%n", &id, &type, &unread, &count, &offset) == 4 && offset > 0) {
        if (id != r->instance || type != 1 || r->state != ML307_HTTP_READ_BODY ||
            (unsigned)offset > length || count != length - (unsigned)offset || count > r->expected - r->used ||
            unread != r->expected - r->used - count) goto bad;
        memcpy(r->body + r->used, (const unsigned char *)frame + offset, count); r->used += count;
        if (!unread) r->state = ML307_HTTP_WAIT_OK;
        return ESP_OK;
    }
    if (!strcmp(text, "ERROR") || !strncmp(text, "+CME ERROR:", 11)) goto bad;
    if (length == 2 && !memcmp(frame, "OK", 2) && r->state == ML307_HTTP_WAIT_OK) r->state = ML307_HTTP_COMPLETE;
    /* Early OK, command echo and other URCs cannot complete a response. */
    return ESP_OK;
bad:
    r->state = ML307_HTTP_FAILED; return ESP_ERR_INVALID_RESPONSE;
}

#ifndef ML307_HOST_TEST
#include "config_store.h"
#include <stdatomic.h>
#include <time.h>
#include <sys/time.h>
#include "esp_log.h"
#include "nvs.h"
#include "driver/uart.h"
#include "esp_timer.h"
#include "network_manager.h"
#include "ml307_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
static ml307_status_t status;
static SemaphoreHandle_t lease, status_lock;
static bool started;
static atomic_bool candidate;
static atomic_uint measured_ms;
static void publish_candidate(bool ready)
{
    bool previous=atomic_exchange(&candidate,ready);
    if(ready)atomic_store(&measured_ms,(unsigned)(esp_timer_get_time()/1000));
    if(previous && !ready && network_manager_transport()==NETWORK_CELLULAR)network_manager_invalidate();
}
static ml307_socket_t socket_core;
static int64_t clock_sample;
static const uart_port_t port=UART_NUM_1;
static int io_write(void *ctx,const void *p,size_t n) { (void)ctx;return uart_write_bytes(port,p,n); }
static int io_read(void *ctx,void *p,size_t n,unsigned ms) { (void)ctx;return uart_read_bytes(port,p,n,pdMS_TO_TICKS(ms)); }
static int64_t io_now(void *ctx) { (void)ctx;return esp_timer_get_time()/1000; }
static void io_line(void *ctx,const char *line)
{
    (void)ctx;
    (void)ml307_at_parse_clock(line,&clock_sample);
    xSemaphoreTake(status_lock,portMAX_DELAY);
    ml307_at_parse_line(&status,line);
    bool ready=status.sim_ready&&status.registered&&status.attached;
    bool probing=status.state==ML307_PROBING;
    xSemaphoreGive(status_lock);
    /* Refresh while a leased OTA exchanges bytes, without another UART owner. */
    if(!probing && atomic_load(&candidate))publish_candidate(ready);
}
static const ml307_socket_io_t uart_io={.write=io_write,.read=io_read,.now=io_now,.line=io_line};
/* On desynchronization drain until a quiet second, bounded at eight seconds.
 * No other task touches the UART while this recovery barrier runs. */
static bool recover(void)
{
    int64_t end=io_now(NULL)+8000,quiet=io_now(NULL); unsigned char b[128];
    while(io_now(NULL)<end) {
        int n=io_read(NULL,b,sizeof b,100);
        if(n<0) return false;
        if(n) quiet=io_now(NULL);
        if(io_now(NULL)-quiet>=1000) {
            ml307_socket_init(&socket_core,&uart_io);
            /* Cleanup may report nonexistent socket. Only a subsequent fresh
             * probe and explicit MIPOPEN event can enable a new TLS session. */
            (void)ml307_socket_command(&socket_core,"AT+MIPCLOSE=0");
            ml307_socket_init(&socket_core,&uart_io);
            return true;
        }
    }
    return false;
}
static esp_err_t probe(void)
{
    xSemaphoreTake(status_lock,portMAX_DELAY);
    memset(&status,0,sizeof status);status.state=ML307_PROBING;status.rssi=99;
    xSemaphoreGive(status_lock);
    int e=0;
    if(socket_core.broken && !recover()) e=-1;
    const char *cmds[]={"AT","ATE0","AT+CPIN?","AT+CEREG?","AT+CGATT?","AT+CSQ"};
    for(unsigned i=0;!e && i<sizeof cmds/sizeof cmds[0];i++) e=ml307_socket_command(&socket_core,cmds[i]);
    xSemaphoreTake(status_lock,portMAX_DELAY);
    status.state=e?ML307_RETRY:!status.sim_ready?ML307_SIM_LOCKED:
        status.registered&&status.attached?ML307_REGISTERED:ML307_REGISTERING;
    bool ready=status.state==ML307_REGISTERED;
    xSemaphoreGive(status_lock);
    publish_candidate(ready);
    if(!e && ready && time(NULL)<1735689600) {
        clock_sample=0;
        int clock_error=ml307_socket_command(&socket_core,"AT+CCLK?");
        if(!clock_error && !clock_sample && !ml307_socket_sync_clock(&socket_core))
            clock_error=ml307_socket_command(&socket_core,"AT+CCLK?");
        if(!clock_error && clock_sample) {
            struct timeval tv={.tv_sec=(time_t)clock_sample,.tv_usec=0};
            if(settimeofday(&tv,NULL)==0)ESP_LOGW("ml307","Clock bootstrapped from unauthenticated modem/network CCLK; TLS validity checks remain mandatory");
        }
        if(socket_core.broken) {publish_candidate(false);return ESP_FAIL;}
    }
    return e?ESP_FAIL:ESP_OK;
}
static void worker(void *unused)
{
    (void)unused;
    for(;;) {
        if(xSemaphoreTake(lease,pdMS_TO_TICKS(100))==pdTRUE) {
            (void)probe();xSemaphoreGive(lease);
        }
        vTaskDelay(pdMS_TO_TICKS(15000));
    }
}
void ml307_at_status(ml307_status_t *out)
{
    if(!out)return;
    if(!status_lock){memset(out,0,sizeof *out);return;}
    xSemaphoreTake(status_lock,portMAX_DELAY);*out=status;xSemaphoreGive(status_lock);
}
bool ml307_at_https_available(void)
{
    if(!started)return false;
    return atomic_load(&candidate) &&
        (unsigned)((unsigned)io_now(NULL)-atomic_load(&measured_ms))<45000;
}
esp_err_t ml307_at_acquire(ml307_socket_t **out)
{
    if(!out||!started)return ESP_ERR_INVALID_STATE;
    *out=NULL;
    if(xSemaphoreTake(lease,pdMS_TO_TICKS(1000))!=pdTRUE)return ESP_ERR_TIMEOUT;
    /* Refresh before each new connection; no stale registration lease. */
    if(probe()!=ESP_OK || !ml307_at_https_available()) {xSemaphoreGive(lease);return ESP_ERR_INVALID_STATE;}
    *out=&socket_core;return ESP_OK;
}
void ml307_at_release(void)
{
    if(!socket_core.broken && socket_core.connected)(void)ml307_socket_close(&socket_core);
    if(socket_core.broken) {
        xSemaphoreTake(status_lock,portMAX_DELAY);status.state=ML307_RETRY;xSemaphoreGive(status_lock);
        publish_candidate(false);
    }
    xSemaphoreGive(lease);
}
esp_err_t ml307_at_start(void)
{
    if(started)return ESP_ERR_INVALID_STATE;
    uint8_t enabled=0;esp_err_t e=config_store_get_u8("cell_cfg","enabled",&enabled);
    if(e==ESP_ERR_NVS_NOT_FOUND||(e==ESP_OK&&!enabled))return ESP_OK;
    if(e!=ESP_OK)return e;
    /* Never advertise a configured private APN while actually dialing default
     * PDP. Reject before installing UART or publishing a candidate. */
    char apn[101]={0};size_t apn_size=sizeof apn;
    e=config_store_get_str("cell_cfg","apn",apn,&apn_size);
    if(e!=ESP_OK&&e!=ESP_ERR_NVS_NOT_FOUND)return e;
    e=ml307_at_validate_apn(apn);
    if(e!=ESP_OK) {ESP_LOGE("ml307","Custom APN requires explicit PDP provisioning; refusing default-APN fallback");return e;}
    int32_t rx=11,tx=12;uint32_t baud=115200;
    e=config_store_get_i32("cell_cfg","rx",&rx);if(e!=ESP_OK&&e!=ESP_ERR_NVS_NOT_FOUND)return e;
    e=config_store_get_i32("cell_cfg","tx",&tx);if(e!=ESP_OK&&e!=ESP_ERR_NVS_NOT_FOUND)return e;
    e=config_store_get_u32("cell_cfg","baud",&baud);if(e!=ESP_OK&&e!=ESP_ERR_NVS_NOT_FOUND)return e;
    if(rx!=11||tx!=12||baud<9600||baud>921600)return ESP_ERR_INVALID_ARG;
    lease=xSemaphoreCreateMutex();status_lock=xSemaphoreCreateMutex();
    if(!lease||!status_lock)return ESP_ERR_NO_MEM;
    const uart_config_t cfg={.baud_rate=(int)baud,.data_bits=UART_DATA_8_BITS,.parity=UART_PARITY_DISABLE,
        .stop_bits=UART_STOP_BITS_1,.flow_ctrl=UART_HW_FLOWCTRL_DISABLE,.source_clk=UART_SCLK_DEFAULT};
    e=uart_driver_install(port,4096,0,0,NULL,0);
    if(e==ESP_OK)e=uart_param_config(port,&cfg);
    if(e==ESP_OK)e=uart_set_pin(port,tx,rx,UART_PIN_NO_CHANGE,UART_PIN_NO_CHANGE);
    if(e!=ESP_OK)return e;
    ml307_socket_init(&socket_core,&uart_io);socket_core.broken=true;
    started=true;
    if(xTaskCreate(worker,"ml307_at",4096,NULL,2,NULL)!=pdPASS){started=false;return ESP_ERR_NO_MEM;}
    network_manager_set_cell_transport(ml307_tls_post,ml307_at_https_available);
    return ESP_OK;
}
#else
bool ml307_at_https_available(void) { return false; }
#endif
