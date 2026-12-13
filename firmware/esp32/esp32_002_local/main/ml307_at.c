#include "ml307_at.h"
#include <stdio.h>
#include <string.h>
void ml307_at_parse_line(ml307_status_t *s, const char *line)
{
    unsigned rssi, ber; int used = 0;
    if (!s || !line) return;
    if (!strcmp(line, "+CPIN: READY")) s->sim_ready = true;
    else if (!strncmp(line, "+CPIN:", 6)) { s->sim_ready = false; s->registered = false; s->attached = false; }
    else if (!strncmp(line, "+CEREG:", 7)) {
        const char *p=line+7;
        while (*p==' ') ++p;
        if (*p<'0'||*p>'5') return;
        unsigned first=(unsigned)(*p++-'0'), stat=first;
        /* A read starts <n>,<stat>; a URC starts <stat> followed by a
         * quoted or empty TAC. The ML307R supports status values 0..5. */
        if (*p==',' && p[1]>='0' && p[1]<='5') {stat=(unsigned)(p[1]-'0'); p+=2;}
        if (*p && *p!=',') return;
        if (*p==',' && p[1] && p[1]!='"' && p[1]!=',') return;
        s->registered=stat==1 || stat==5;
        s->registration_idle=stat==0;
        s->reg_status_plus_one=stat+1;
    }
    else if (!strcmp(line, "+CGATT: 1")) { s->attached = true; s->attachment_reported = true; }
    else if (!strcmp(line, "+CGATT: 0")) { s->attached = false; s->attachment_reported = true; }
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
    /* ML307R Communication Flow Examples 5.1: digits are already UTC.
     * The suffix describes the local zone and is validated above. */
    int64_t utc=days*86400+h*3600+min*60+sec;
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

/* OneMO 4G V1.8.1 §§7.4-7.5 pp94-97: read all contexts, never select or
 * reconfigure a CID/APN. Query phases prevent unsolicited/stale lines granting
 * readiness. A malformed or incomplete snapshot is UNKNOWN even if another
 * context happened to look usable. */
#ifdef ESP_PLATFORM
#include "lwip/sockets.h" /* IDF provides AF_INET{,6} and inet_pton here. */
#else
#include <arpa/inet.h>
#endif
static bool address_usable(const char *text, int family)
{
    unsigned char b[16] = {0};
    if (inet_pton(family,text,b) != 1) return false;
    if (family == AF_INET)
        return b[0] != 0 && b[0] != 127 && b[0] < 224 && !(b[0] == 169 && b[1] == 254);
    static const unsigned char zero[16] = {0};
    static const unsigned char loopback[16] = {[15]=1};
    return memcmp(b,zero,16) && memcmp(b,loopback,16) && b[0] != 0xff &&
        !(b[0] == 0xfe && (b[1] & 0xc0) == 0x80);
}
bool ml307_at_status_eligible(const ml307_status_t *s)
{
    return s && s->sim_ready && s->registered && s->attached && s->pdp_state == ML307_PDP_READY;
}
typedef struct {
    ml307_socket_io_t original;
    ml307_status_t *status;
    unsigned phase, act_seen, addr_seen;
    bool malformed;
} pdp_query_t;
static void pdp_error(pdp_query_t *q, const char *reason)
{
    if (!q->status->pdp_error[0]) snprintf(q->status->pdp_error,sizeof q->status->pdp_error,"%s",reason);
    q->malformed = true;
}
static void skip_space(const char **p) { while (**p == ' ') ++*p; }
static bool decimal(const char **p, unsigned *out)
{
    skip_space(p);
    if (**p < '0' || **p > '9') return false;
    unsigned n = 0;
    do { n = n*10 + (unsigned)(*(*p)++ - '0'); if (n > 255) return false; } while (**p >= '0' && **p <= '9');
    skip_space(p); *out = n; return true;
}
static ml307_pdp_context_t *context(pdp_query_t *q, unsigned cid)
{
    for (unsigned i=0;i<q->status->pdp_context_count;i++)
        if (q->status->pdp_contexts[i].cid == cid) return &q->status->pdp_contexts[i];
    return NULL;
}
static bool parse_address(const char **p, ml307_pdp_context_t *c)
{
    skip_space(p);
    if (**p != '"') return false;
    const char *start=++*p, *end=strchr(start,'"');
    if (!end || (size_t)(end-start) >= 46) return false;
    char text[46]; memcpy(text,start,(size_t)(end-start)); text[end-start]=0;
    *p=end+1; skip_space(p);
    if (!*text) return true; /* Explicit no-address result. */
    unsigned char bytes[16];
    if (inet_pton(AF_INET,text,bytes)==1) {
        if (c->ipv4[0] || strlen(text)>=sizeof c->ipv4) return false;
        strcpy(c->ipv4,text);
    } else if (inet_pton(AF_INET6,text,bytes)==1) {
        if (c->ipv6[0]) return false;
        strcpy(c->ipv6,text);
    } else return false;
    return true;
}
static void pdp_line(void *ctx, const char *line)
{
    pdp_query_t *q=ctx; const char *p; unsigned cid, active;
    if (!strcmp(line,"ERROR") || !strncmp(line,"+CME ERROR:",11)) {
        /* Prefer the actual modem terminal over an earlier parse diagnostic. */
        snprintf(q->status->pdp_error,sizeof q->status->pdp_error,"%s",line);
        pdp_error(q,line);
    }
    else if (!strncmp(line,"+CGACT:",7)) {
        p=line+7;
        if (q->phase != 1 || !decimal(&p,&cid) || cid >= ML307_PDP_MAX_CONTEXTS || *p++ != ',' ||
            !decimal(&p,&active) || active > 1 || *p || (q->act_seen & (1u<<cid))) pdp_error(q,"Malformed/duplicate CGACT response");
        else {
            q->act_seen |= 1u<<cid;
            ml307_pdp_context_t *c=&q->status->pdp_contexts[q->status->pdp_context_count++];
            c->cid=cid; c->active=active==1;
        }
    } else if (!strncmp(line,"+CGPADDR:",9)) {
        p=line+9; ml307_pdp_context_t *c=NULL;
        if (q->phase != 2 || !decimal(&p,&cid) || cid >= ML307_PDP_MAX_CONTEXTS ||
            !(c=context(q,cid)) || (q->addr_seen & (1u<<cid))) pdp_error(q,"Malformed/duplicate CGPADDR CID");
        else {
            q->addr_seen |= 1u<<cid;
            if (*p) {
                if (*p++ != ',' || !parse_address(&p,c)) pdp_error(q,"Malformed CGPADDR address");
                else if (*p && (*p++ != ',' || !parse_address(&p,c))) pdp_error(q,"Malformed CGPADDR second address");
                if (*p) pdp_error(q,"Trailing CGPADDR data");
            }
        }
    }
    if (q->original.line) q->original.line(q->original.ctx,line);
}
static int pdp_write(void *ctx,const void *p,size_t n)
{ pdp_query_t *q=ctx; return q->original.write(q->original.ctx,p,n); }
static int pdp_read(void *ctx,void *p,size_t n,unsigned ms)
{ pdp_query_t *q=ctx; return q->original.read(q->original.ctx,p,n,ms); }
static int64_t pdp_now(void *ctx)
{ pdp_query_t *q=ctx; return q->original.now(q->original.ctx); }
static bool pdp_valid(void *ctx)
{ pdp_query_t *q=ctx; return !q->original.valid || q->original.valid(q->original.ctx); }
esp_err_t ml307_at_query_pdp(ml307_socket_t *socket, ml307_status_t *s)
{
    if (!socket || !s) return ESP_ERR_INVALID_ARG;
    s->pdp_state=ML307_PDP_UNKNOWN; s->pdp_context_count=0; s->active_cid=0;
    s->ipv4[0]=s->ipv6[0]=s->pdp_error[0]=0;
    memset(s->pdp_contexts,0,sizeof s->pdp_contexts);
    pdp_query_t q={.original=socket->io,.status=s,.phase=1};
    socket->io=(ml307_socket_io_t){.ctx=&q,.write=pdp_write,.read=pdp_read,.now=pdp_now,.line=pdp_line,.valid=pdp_valid};
    int e=ml307_socket_command(socket,"AT+CGACT?");
    if (e) pdp_error(&q,"CGACT query failed (UART/timeout/cancel)");
    if (!q.act_seen) pdp_error(&q,"CGACT returned no context state");
    if (!e && !q.malformed) {
        q.phase=2;
        e=ml307_socket_command(socket,"AT+CGPADDR");
        if (e) pdp_error(&q,"CGPADDR query failed (UART/timeout/cancel)");
    }
    socket->io=q.original;
    bool active=false;
    for (unsigned i=0;i<s->pdp_context_count;i++) {
        ml307_pdp_context_t *c=&s->pdp_contexts[i];
        if (!c->active) continue;
        active=true;
        if (!(q.addr_seen & (1u<<c->cid))) pdp_error(&q,"CGPADDR missing active CID");
        if (s->pdp_state != ML307_PDP_READY && (address_usable(c->ipv4,AF_INET) || address_usable(c->ipv6,AF_INET6))) {
            s->pdp_state=ML307_PDP_READY; s->active_cid=c->cid;
            strcpy(s->ipv4,c->ipv4); strcpy(s->ipv6,c->ipv6);
        }
    }
    if (q.malformed) { s->pdp_state=ML307_PDP_UNKNOWN; s->active_cid=0; s->ipv4[0]=s->ipv6[0]=0; return ESP_ERR_INVALID_RESPONSE; }
    if (s->pdp_state != ML307_PDP_READY) s->pdp_state=active?ML307_PDP_ACTIVE_WITHOUT_ADDRESS:ML307_PDP_INACTIVE;
    return ESP_OK;
}

#ifndef ML307_HOST_TEST
#include "config_store.h"
#include "event_journal.h"
#include "runtime_events.h"
#include <stdatomic.h>
#include <time.h>
#include <sys/time.h>
#include "esp_log.h"
#include "nvs.h"
#include "driver/uart.h"
#include "esp_rom_gpio.h"
#include "esp_timer.h"
#include "network_manager.h"
#include "ml307_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
static ml307_status_t status;
static SemaphoreHandle_t lease, status_lock;
static bool started;
static ml307_socket_t socket_core;
static int64_t clock_sample;
_Static_assert(ML307_UART_NUMBER == UART_NUM_2, "ML307 must use UART2; UART0 debug/UART1 ISP reserved");
static const uart_port_t port=UART_NUM_2;
static bool report_sample;
/* Written only by the exclusive UART owner, including reads made by a
 * cellular session while the worker is idle. */
static bool auto_select_attempted, registration_denied;
static unsigned selection_states;
static unsigned standby_fault_since, last_fault_sample, unregistered_since, last_registration_probe;
static int io_write(void *ctx,const void *p,size_t n)
{ (void)ctx; return uart_write_bytes(port,p,n); }
static int io_read(void *ctx,void *p,size_t n,unsigned ms)
{ (void)ctx; return uart_read_bytes(port,p,n,pdMS_TO_TICKS(ms)); }
static int64_t io_now(void *ctx) { (void)ctx;return esp_timer_get_time()/1000; }
static void io_line(void *ctx,const char *line)
{
    (void)ctx;
    if (!strncmp(line,"+MPING:",7) || !strncmp(line,"+COPS:",6) ||
        (report_sample && (!strncmp(line,"+CSQ:",5) || !strncmp(line,"+CEREG:",7) ||
         !strncmp(line,"+CGATT:",7) || !strncmp(line,"+CPIN:",6) ||
         !strncmp(line,"+CGACT:",7) || !strncmp(line,"+CGPADDR:",9)))) {
        ESP_LOGI("ml307_diag","RX %s",line);
    }
    (void)ml307_at_parse_clock(line,&clock_sample);
    xSemaphoreTake(status_lock,portMAX_DELAY);
    ml307_at_parse_line(&status,line);
    if (!strncmp(line,"+CEREG:",7) && status.reg_status_plus_one) {
        unsigned reg=status.reg_status_plus_one-1;
        if (reg==3) registration_denied=true;
        if (auto_select_attempted) selection_states |= 1u<<reg;
    }
    bool ready=ml307_at_status_eligible(&status);
    bool probing=status.state==ML307_PROBING;
    xSemaphoreGive(status_lock);
    /* Refresh while a leased OTA exchanges bytes, without another UART owner. */
    if(!probing && ml307_at_https_available()) network_manager_publish_cellular(ready);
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
            if(ml307_socket_command(&socket_core,"AT")) return false;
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
    for(unsigned i=0;!e && i<sizeof cmds/sizeof cmds[0];i++) {
        e=ml307_socket_command(&socket_core,cmds[i]);
        if(e)ESP_LOGW("ml307","No valid response to %s",cmds[i]);
    }
    /* Parse into a private PDP snapshot, then atomically publish it alongside
     * the latest SIM/registration URCs. No half-parsed PDP status is exposed. */
    ml307_status_t snapshot={0};
    bool basic_ok = !e;
    if (!e) e=ml307_at_query_pdp(&socket_core,&snapshot);
    else snprintf(snapshot.pdp_error,sizeof snapshot.pdp_error,"Basic modem query failed");
    if(e) ESP_LOGW("ml307","PDP qualification unknown: %s",snapshot.pdp_error);
    xSemaphoreTake(status_lock,portMAX_DELAY);
    snapshot.sim_ready=status.sim_ready; snapshot.registered=status.registered;
    snapshot.reg_status_plus_one=status.reg_status_plus_one;
    snapshot.registration_idle=status.registration_idle;
    snapshot.attachment_reported=status.attachment_reported;
    snapshot.attached=status.attached; snapshot.rssi=status.rssi;
    status=snapshot;
    status.state=e?ML307_RETRY:!status.sim_ready?ML307_SIM_LOCKED:
        status.registered&&status.attached?ML307_REGISTERED:ML307_REGISTERING;
    bool ready=ml307_at_status_eligible(&status);
    xSemaphoreGive(status_lock);
    unsigned sampled = (unsigned)(esp_timer_get_time()/1000000);
    if (basic_ok && snapshot.sim_ready && snapshot.reg_status_plus_one && !snapshot.registered) {
        if (!unregistered_since || sampled-last_registration_probe>45u) unregistered_since=sampled;
        last_registration_probe=sampled;
    } else unregistered_since=0;
    if (basic_ok && snapshot.sim_ready && snapshot.registration_idle &&
        snapshot.attachment_reported && !snapshot.attached) {
        if (!standby_fault_since || sampled - last_fault_sample > 45u) standby_fault_since = sampled;
        last_fault_sample = sampled;
    } else standby_fault_since = 0;
    network_manager_publish_cellular(ready);
    if(!e && ready && time(NULL)<1735689600) {
        clock_sample=0;
        int clock_error=ml307_socket_command(&socket_core,"AT+CCLK?");
        if(!clock_error && !clock_sample && !ml307_socket_sync_clock(&socket_core))
            clock_error=ml307_socket_command(&socket_core,"AT+CCLK?");
        if(!clock_error && clock_sample) {
            struct timeval tv={.tv_sec=(time_t)clock_sample,.tv_usec=0};
            if(settimeofday(&tv,NULL)==0)ESP_LOGW("ml307","Clock bootstrapped from unauthenticated modem/network CCLK, UTC epoch %lld; TLS validity checks remain mandatory",(long long)clock_sample);
        }
        if(socket_core.broken) {network_manager_publish_cellular(false);return ESP_FAIL;}
    }
    return e?ESP_FAIL:ESP_OK;
}
static atomic_uint recovery_requested_at;
static TaskHandle_t modem_worker;
static uint32_t last_recovery_attempt;
#define RECOVERY_ACK_AGE_SEC 240u
#define RECOVERY_REQUEST_TTL_SEC 60u
#define RECOVERY_COOLDOWN_SEC 900u

esp_err_t ml307_at_request_reregistration(void)
{
    if (!modem_worker) return ESP_ERR_INVALID_STATE;
    unsigned now = (unsigned)(esp_timer_get_time() / 1000000);
    unsigned idle = 0;
    if (!now || !atomic_compare_exchange_strong(&recovery_requested_at, &idle, now))
        return ESP_ERR_INVALID_STATE;
    xTaskNotifyGive(modem_worker);
    return ESP_OK;
}

static bool recovery_allowed(unsigned request, unsigned now)
{
    unsigned ack = network_manager_last_ack_sec();
    network_transport_t route = network_manager_transport();
    return request && now >= request && now - request <= RECOVERY_REQUEST_TTL_SEC &&
        now >= ack && now - ack >= RECOVERY_ACK_AGE_SEC &&
        !((route == NETWORK_ETHERNET || route == NETWORK_WIFI) && network_manager_server_online());
}

/* Caller owns the exclusive modem UART lease. Reset only after a fresh AT
 * response and a final check that ERP has not recovered while waiting. */
static bool healthy_wired(unsigned now)
{
    unsigned ack = network_manager_last_ack_sec();
    return ack && now >= ack && now - ack <= 90u &&
        network_manager_last_ack_route() == NETWORK_ETHERNET &&
        network_manager_transport() == NETWORK_ETHERNET && network_manager_server_online();
}
/* Invoked by the modem worker while it owns the UART. An outage gets a
 * diagnostic after the first minute, then a bounded refresh every 15 minutes.
 * Duplicate reports are suppressed; a new outage gets a fresh baseline. */
static int registration_diagnostic(bool before_recovery, ml307_diag_t *out)
{
    static unsigned next_poll, observed_fault;
    static char last[EVENT_JOURNAL_PAYLOAD_MAX+1];
    unsigned now=(unsigned)(esp_timer_get_time()/1000000);
    if (observed_fault != unregistered_since) {
        observed_fault=unregistered_since;
        next_poll=0;
        last[0]=0;
    }
    if (!before_recovery && (!unregistered_since || now-unregistered_since<60u || now<next_poll)) return -1;
    next_poll=now+900u;
    ml307_diag_t d;
    ml307_socket_diagnose(&socket_core,&d);
    int reg=status.reg_status_plus_one ? (int)status.reg_status_plus_one-1 : -1;
    char body[EVENT_JOURNAL_PAYLOAD_MAX+1];
    int n=snprintf(body,sizeof body,
        "{\"phase\":\"cell_diag\",\"preRecovery\":%s,\"reg\":%d,\"cfun\":%d,\"selection\":%d,"
        "\"carrier\":\"%s\",\"rat\":%d,\"cause\":\"%s\",\"vendorCode\":%d,\"rsrqRaw\":%d,\"rsrpRaw\":%d}",
        before_recovery?"true":"false",reg,d.cfun,d.selection,d.carrier,d.rat,d.cause,d.cause_code,d.rsrq,d.rsrp);
    if (n>0 && (size_t)n<sizeof body && strcmp(last,body)) {
        if (event_journal_submit(RUNTIME_EVENT_NETWORK,body,(size_t)n,esp_timer_get_time()/1000)==ESP_OK)
            memcpy(last,body,(size_t)n+1);
        ESP_LOGI("ml307_diag","%s",body);
    }
    if (out) *out=d;
    return d.cfun;
}
/* Reset the one-shot latch only after a fully eligible packet context.
 * Searching, a rejected attempt and a later return to idle are the same
 * outage. Report each different observation during the following 10 min;
 * healthy recovery is recorded even if it occurs later. */
static unsigned select_started, last_observation, last_observation_at;
static bool post_denial_read;
static void record_selection_cause(void)
{
    if (socket_core.broken) return;
    ml307_diag_t d;
    ml307_socket_read_reject(&socket_core,&d);
    char body[120];
    int n=snprintf(body,sizeof body,"{\"phase\":\"cell_select_cause\",\"report\":\"%s\",\"vendorCode\":%d}",
                   d.cause,d.cause_code);
    (void)event_journal_submit(RUNTIME_EVENT_NETWORK,body,(size_t)n,esp_timer_get_time()/1000);
}
static void observe_auto_selection(void)
{
    bool ready=ml307_at_status_eligible(&status);
    if (auto_select_attempted && registration_denied && !post_denial_read && !socket_core.broken) {
        post_denial_read=true;
        record_selection_cause();
    }
    if (auto_select_attempted && select_started) {
        unsigned now=(unsigned)(esp_timer_get_time()/1000000);
        unsigned state=status.reg_status_plus_one | (status.attached?16u:0u) |
            ((unsigned)status.pdp_state<<5) | (selection_states<<8);
        if (ready || (now-select_started<=600u && (state!=last_observation ||
            (!last_observation_at || now-last_observation_at>=120u)))) {
            char body[192];
            int n=snprintf(body,sizeof body,"{\"phase\":\"cell_select_state\",\"elapsedSec\":%u,"
                "\"reg\":%d,\"attached\":%d,\"pdp\":%u,\"seenMask\":%u,\"ready\":%s}",
                now-select_started,(int)status.reg_status_plus_one-1,
                status.attachment_reported?(int)status.attached:-1,(unsigned)status.pdp_state,
                selection_states,ready?"true":"false");
            if (event_journal_submit(RUNTIME_EVENT_NETWORK,body,(size_t)n,esp_timer_get_time()/1000)==ESP_OK) {
                last_observation=state; last_observation_at=now;
            }
        }
    }
    if (ready) {
        auto_select_attempted=false; registration_denied=false;
        select_started=0; last_observation_at=0; selection_states=0;
    }
}
static bool operator_blocks_retry(const char *cause)
{
    return !strcmp(cause,"not_allowed") || !strcmp(cause,"not_subscribed") ||
        !strcmp(cause,"congestion") || !strcmp(cause,"authentication");
}
static void select_operator_once(void)
{
    int urc_cme=-1,select_cme=-1;
    auto_select_attempted=true;
    selection_states=1u;
    post_denial_read=false;
    select_started=(unsigned)(esp_timer_get_time()/1000000);
    int urc=ml307_socket_enable_reg_urc(&socket_core,&urc_cme);
    /* Demand an actual fresh CEREG record; a bare OK is insufficient. */
    xSemaphoreTake(status_lock,portMAX_DELAY);
    status.registration_idle=false;
    xSemaphoreGive(status_lock);
    bool eligible=urc>=0 && !ml307_socket_command(&socket_core,"AT+CEREG?") &&
        status.registration_idle && !registration_denied &&
        healthy_wired((unsigned)(esp_timer_get_time()/1000000));
    int result=eligible ? ml307_socket_select_auto(&socket_core,&select_cme) : -2;
    if (result==1 || registration_denied) {
        post_denial_read=registration_denied;
        record_selection_cause();
    }
    if (!eligible) {
        auto_select_attempted=false;
        select_started=0;
    }
    const char *label=result==-2?"skipped":result<0?"unknown":result==0?"ok":"error";
    char body[180];
    int n=snprintf(body,sizeof body,"{\"phase\":\"cell_select\",\"command\":\"COPS=0\",\"terminal\":\"%s\","
        "\"cme\":%d,\"urcMode1Terminal\":%d,\"urcCme\":%d,\"seenMask\":%u}",
        label,select_cme,urc,urc_cme,selection_states);
    (void)event_journal_submit(RUNTIME_EVENT_NETWORK,body,(size_t)n,esp_timer_get_time()/1000);
}
static bool service_recovery_request(void)
{
    unsigned request = atomic_exchange(&recovery_requested_at, 0);
    unsigned now = (unsigned)(esp_timer_get_time() / 1000000);
    bool offline = recovery_allowed(request, now);
    bool standby = standby_fault_since && now - standby_fault_since >= 180u &&
        now - last_fault_sample <= 45u && healthy_wired(now);
    unsigned cooldown = offline ? RECOVERY_COOLDOWN_SEC : 3600u;
    if (auto_select_attempted || registration_denied || (!offline && !standby) ||
        (last_recovery_attempt && now - last_recovery_attempt < cooldown)) return false;
    last_recovery_attempt = now;
    bool responsive = !socket_core.connected && (!socket_core.broken || recover()) &&
        ml307_socket_command(&socket_core, "AT") == 0;
    ml307_diag_t d={.selection=-1};
    int mode = responsive ? registration_diagnostic(true,&d) : -1;
    /* An optional diagnostic can time out on a different modem revision.
     * Recover the UART and repeat only the mandatory CFUN read before acting. */
    if (responsive && (socket_core.broken || mode<0)) {
        responsive = !socket_core.broken || recover();
        mode = responsive ? ml307_socket_functionality(&socket_core) : -1;
    }
    now = (unsigned)(esp_timer_get_time() / 1000000);
    if (offline ? !recovery_allowed(request, now) : !healthy_wired(now)) return false;
    const char *result = "at_unavailable";
    bool issued = false;
    if (registration_denied || operator_blocks_retry(d.cause)) {
        registration_denied=true;
        result="network_backoff";
    } else if (mode == 0 || mode == 4) {
        issued = true;
        result = ml307_socket_command(&socket_core, "AT+CFUN=1") == 0 ?
            "radio_enabled" : "radio_enable_unconfirmed";
    } else if (mode == 1 && standby && !offline && (status.rssi == 99 || status.rssi < 4)) {
        result = "no_usable_signal";
    } else if (mode==1 && !offline) {
        if (d.selection==0 && status.registration_idle && status.attachment_reported && !status.attached) {
            select_operator_once();
            return true;
        }
        result="operator_mode_unchanged";
    } else if (mode == 1) {
        issued = true;
        result = ml307_socket_reboot(&socket_core) == 0 ? "reboot_confirmed" : "reboot_unconfirmed";
    } else if (responsive) result = "mode_unknown";
    if (issued) network_manager_publish_cellular(false);
    char body[128];
    int n = snprintf(body, sizeof body,
        "{\"phase\":\"modem_recovery\",\"standby\":%s,\"cfun\":%d,\"result\":\"%s\"}",
        offline ? "false" : "true", mode, result);
    (void)event_journal_submit(RUNTIME_EVENT_NETWORK, body, (size_t)n, esp_timer_get_time()/1000);
    ESP_LOGW("ml307", "Modem recovery standby=%d CFUN=%d %s", !offline, mode, result);
    return issued;
}
static void worker(void *unused)
{
    (void)unused;
    int64_t next_sample = 0;
    bool ping_issued = false;
    for(;;) {
        if(xSemaphoreTake(lease,pdMS_TO_TICKS(100))==pdTRUE) {
            int64_t now = io_now(NULL);
            report_sample = now >= next_sample;
            if(report_sample) next_sample = now + 60000;
            esp_err_t result = probe();
            observe_auto_selection();
            if (service_recovery_request()) {
                report_sample = false;
                ping_issued = false;
                xSemaphoreGive(lease);
                vTaskDelay(pdMS_TO_TICKS(15000));
                continue;
            }
            (void)registration_diagnostic(false,NULL);
            bool ready = result == ESP_OK && ml307_at_https_available();
            if(!ready) ping_issued = false;
            if(ready && (report_sample || !ping_issued)) {
                /* TCP/IP manual 3.12: command OK accepts the request. Only
                 * a subsequent +MPING: 0,... is an ICMP reply. The shared
                 * socket parser delivers late URCs during subsequent reads. */
                if(!ml307_socket_command(&socket_core,"AT+COPS?") && !ping_issued) {
                    const char *command = "AT+MPING=\"223.5.5.5\",3,1,16";
                    ESP_LOGI("ml307_diag","TX %s",command);
                    ping_issued = ml307_socket_command(&socket_core,command)==0;
                }
            }
            report_sample = false;
            xSemaphoreGive(lease);
        }
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(15000));
    }
}
bool ml307_at_try_status(ml307_status_t *out)
{
    if (!out || !status_lock || xSemaphoreTake(status_lock, 0) != pdTRUE) return false;
    *out = status;
    xSemaphoreGive(status_lock);
    return true;
}
void ml307_at_status(ml307_status_t *out)
{
    if(!out)return;
    if(!status_lock){memset(out,0,sizeof *out);return;}
    xSemaphoreTake(status_lock,portMAX_DELAY);*out=status;xSemaphoreGive(status_lock);
}
bool ml307_at_https_available(void)
{
    return network_manager_cellular_available();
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
        network_manager_publish_cellular(false);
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
    int32_t rx=ML307_UART_RX_GPIO,tx=ML307_UART_TX_GPIO;uint32_t baud=ML307_UART_DEFAULT_BAUD;
    e=config_store_get_i32("cell_cfg","rx",&rx);if(e!=ESP_OK&&e!=ESP_ERR_NVS_NOT_FOUND)return e;
    e=config_store_get_i32("cell_cfg","tx",&tx);if(e!=ESP_OK&&e!=ESP_ERR_NVS_NOT_FOUND)return e;
    e=config_store_get_u32("cell_cfg","baud",&baud);if(e!=ESP_OK&&e!=ESP_ERR_NVS_NOT_FOUND)return e;
    if(rx!=ML307_UART_RX_GPIO||tx!=ML307_UART_TX_GPIO||baud<ML307_UART_MIN_BAUD||baud>ML307_UART_MAX_BAUD)return ESP_ERR_INVALID_ARG;
    lease=xSemaphoreCreateMutex();status_lock=xSemaphoreCreateMutex();
    if(!lease||!status_lock)return ESP_ERR_NO_MEM;
    const uart_config_t cfg={.baud_rate=(int)baud,.data_bits=UART_DATA_8_BITS,.parity=UART_PARITY_DISABLE,
        .stop_bits=UART_STOP_BITS_1,.flow_ctrl=UART_HW_FLOWCTRL_DISABLE,.source_clk=UART_SCLK_DEFAULT};
    e=uart_driver_install(port,4096,0,0,NULL,0);
    if(e==ESP_OK)e=uart_param_config(port,&cfg);
    /* The UART driver connects the RX matrix signal but does not select
     * GPIO mode on the RX pad. Select it explicitly before attaching UART2. */
    if(e==ESP_OK)esp_rom_gpio_pad_select_gpio((uint32_t)rx);
    if(e==ESP_OK)e=uart_set_pin(port,tx,rx,UART_PIN_NO_CHANGE,UART_PIN_NO_CHANGE);
    if(e!=ESP_OK)return e;
    ml307_socket_init(&socket_core,&uart_io);socket_core.broken=true;
    started=true;
    if(xTaskCreate(worker,"ml307_at",4096,NULL,2,&modem_worker)!=pdPASS){started=false;return ESP_ERR_NO_MEM;}
    network_manager_set_cell_transport(ml307_tls_post);
    return ESP_OK;
}
#else
bool ml307_at_https_available(void) { return false; }
#endif
