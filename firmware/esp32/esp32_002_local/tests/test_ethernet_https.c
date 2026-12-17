/* Reuse the unchanged fault-capable SDK boundary fake from the original suite. */
#define main original_regression_main
#define esp_transport_connect_async original_connect_async
#define esp_transport_read original_transport_read
#define esp_http_client_perform original_perform
#define esp_http_client_set_header original_set_header
#define esp_tls_get_and_clear_last_error original_tls_error
#include "test_provision_session_transport.c"
#undef esp_http_client_set_header
#undef esp_tls_get_and_clear_last_error
#undef main
#undef esp_http_client_perform
#undef esp_transport_connect_async
#undef esp_transport_read
int esp_transport_connect_async(esp_transport_handle_t, const char *, int, int);
int esp_transport_read(esp_transport_handle_t, char *, int, int);
#include "esp_netif.h"
#include "wifi_link.h"
#include "ethernet_link.h"
#include "network_manager.h"
#include "ml307_tls.h"
#include <net/if.h>
#include <sys/socket.h>
#include <netinet/in.h>
esp_err_t esp_http_client_perform(esp_http_client_handle_t);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t, const char *, const char *);
esp_err_t esp_tls_get_and_clear_last_error(void *, int *, int *);
#include <sys/time.h>
static int64_t fixture_wall_ms = 1790000000123LL;
#if CONFIG_CAB_ETHERNET_ONLY
static int fixture_gettimeofday(struct timeval *tv, void *tz)
{
    (void)tz;
    tv->tv_sec = fixture_wall_ms / 1000;
    tv->tv_usec = fixture_wall_ms % 1000 * 1000;
    return 0;
}
#define gettimeofday fixture_gettimeofday
#endif
#include "../main/erp_https.c"
#undef gettimeofday
#undef close

static esp_netif_t wifi = {1}, eth = {3};
static bool wifi_up = true, eth_up = true;
static uint32_t wifi_epoch = 7, eth_epoch = 9, generation = 11;
static network_transport_t active = NETWORK_WIFI;
static int expected_interface = 3, dns_fault, dns_calls, socket_closed, interface_seen, tls_bindings;
static int fail_bind, change_on_post, read_mode;
static bool main_resolver;
static unsigned char packet[160]; static size_t packet_len;
uint32_t esp_random(void) { return 0xabcd; }
bool wifi_link_has_ip(void) { return wifi_up; }
bool ethernet_link_has_ip(void) { return eth_up; }
uint32_t wifi_link_session(void) { return wifi_epoch; }
uint32_t ethernet_link_session(void) { return eth_epoch; }
esp_netif_t *wifi_link_netif(void) { return &wifi; }
esp_netif_t *ethernet_link_netif(void) { return &eth; }
esp_err_t wifi_link_get_ifname(char *p, size_t n) { assert(n >= 6); strcpy(p,"st1"); return ESP_OK; }
esp_err_t ethernet_link_get_ifname(char *p, size_t n) { assert(n >= 6); strcpy(p,"en3"); return ESP_OK; }
network_transport_t network_manager_transport(void) { return active; }
bool network_manager_is_current(uint32_t g) { return g == generation; }
uint32_t network_manager_generation(void) { return generation; }
uint32_t server_session_generation(void) { return generation; }
bool server_session_ready(void) { return true; }
bool server_session_legacy_mode(void) { return false; }
const char *erp_gateway_origin(void) { return "https://candidate.example"; }
const char *erp_gateway_authorization(void) { return "Bearer test"; }
bool ml307_tls_valid(ml307_tls_stream_t *s) { (void)s; return false; }
void ml307_tls_close(ml307_tls_stream_t *s) { (void)s; }
esp_err_t ml307_tls_open(const char *u,const char *a,const char *o,ml307_tls_stream_t **s,int *status) { (void)u;(void)a;(void)o;(void)s;(void)status;return ESP_FAIL; }
int ml307_tls_read(ml307_tls_stream_t *s,void *b,size_t n) { (void)s;(void)b;(void)n;return -1; }
esp_err_t esp_netif_get_dns_info(esp_netif_t *n,int server,esp_netif_dns_info_t *d)
{
    assert(n->id == expected_interface); ++dns_calls;
    memset(d,0,sizeof *d); d->ip.type = ESP_IPADDR_TYPE_V4;
    if (dns_fault == 7) return ESP_FAIL;
    d->ip.u_addr.ip4.addr = htonl(0xc0000200u + (unsigned)n->id + (unsigned)server*10); return ESP_OK;
}
int fake_socket(int af,int type,int proto) { assert(af == AF_INET && type == SOCK_DGRAM && proto == IPPROTO_UDP); interface_seen=0; return 50; }
static int nodelay_calls;
int esp_transport_get_socket(esp_transport_handle_t t) { assert(t->base);return 51; }
int fake_setsockopt(int fd,int level,int key,const void *v,socklen_t n)
{
    if(fd==51) { assert(level==IPPROTO_TCP && key==TCP_NODELAY && n==sizeof(int) && *(const int *)v==1); ++nodelay_calls; return 0; }
    assert(fd == 50 && level == SOL_SOCKET);
    if (key == SO_BINDTODEVICE) { assert(n == sizeof(struct ifreq)); assert(!strcmp(((const struct ifreq *)v)->ifr_name,expected_interface == 3 ? "en3" : "st1")); interface_seen=1; if(fail_bind)return -1; }
    else assert(key == SO_RCVTIMEO || key == SO_SNDTIMEO);
    return 0;
}
int fake_connect(int fd,const struct sockaddr *p,socklen_t n)
{
    const struct sockaddr_in *peer=(const struct sockaddr_in *)p;
    assert(fd == 50 && interface_seen && n == sizeof *peer && peer->sin_port == htons(53));
    unsigned a=ntohl(peer->sin_addr.s_addr); main_resolver=(a==0xc0000200u+(unsigned)expected_interface); assert(a == 0xc0000200u+(unsigned)expected_interface || a == 0xc000020au+(unsigned)expected_interface); return 0;
}
ssize_t fake_send(int fd,const void *b,size_t n,int flags) { assert(fd==50 && !flags && n<=sizeof packet); memcpy(packet,b,n);packet_len=n;return (ssize_t)n; }
ssize_t fake_recv(int fd,void *b,size_t n,int flags)
{
    assert(fd==50 && !flags && n>=packet_len+16); clock_us+=250000;
    if (dns_fault == 1 || (dns_fault == 8 && main_resolver)) { errno=EAGAIN;return -1; }
    if (dns_fault == 6) { ++eth_epoch;errno=EAGAIN;return -1; }
    unsigned char *p=b;memcpy(p,packet,packet_len);p[2]=0x81;p[3]=0x80;p[7]=1;
    size_t o=packet_len;unsigned char answer[]={0xc0,0x0c,0,1,0,1,0,0,0,30,0,4,192,0,2,42};memcpy(p+o,answer,sizeof answer);o+=sizeof answer;
    if(dns_fault==2)p[2]|=2; /* truncated: never TCP/global DNS fallback */
    if(dns_fault==3)p[1]^=1; /* mismatched ID: wait, never accept */
    if(dns_fault==4)p[12]^=1; /* question mismatch */
    if(dns_fault==5)p[packet_len+1]=0xff; /* owner compression OOB */
    return (ssize_t)o;
}
int fake_close(int fd) { assert(fd==50);++socket_closed;return 0; }
void esp_transport_ssl_set_interface_name(esp_transport_handle_t t,struct ifreq *i)
{ assert(t->base && !strcmp(i->ifr_name,expected_interface==3?"en3":"st1"));++tls_bindings; }
static bool stamp_active;
static unsigned stamp_writes;
esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *k, const char *v)
{
    if (!strcmp(k, "X-ADH-Poll-Sent-At-Ms")) {
        assert(!stamp_active && strlen(v) == 13 && atoll(v) == fixture_wall_ms);
        stamp_active = true;
        ++stamp_writes;
    }
    return original_set_header(c,k,v);
}
esp_err_t esp_http_client_delete_header(esp_http_client_handle_t c, const char *k)
{
    (void)c;
    assert(!strcmp(k, "X-ADH-Poll-Sent-At-Ms") && stamp_active);
    stamp_active = false;
    return ESP_OK;
}
static bool fail_tcp, fail_tls_unknown;
esp_err_t esp_tls_get_and_clear_last_error(void *t, int *e, int *f)
{
    esp_err_t err = original_tls_error(t,e,f);
#if CONFIG_CAB_ETHERNET_ONLY
    if (fail_tcp) return ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST;
#endif
    return err;
}
static int injected_reply_ms, delayed_post_calls;
static int async_steps;
int esp_transport_connect_async(esp_transport_handle_t t, const char *host, int port, int ms)
{
    if (t->base && async_steps) {
        clock_us += 70000;
        if (--async_steps) return 0; /* handshake is in progress */
    }
    return original_connect_async(t, host, port, ms);
}
#if CONFIG_CAB_ETHERNET_ONLY
static int finalize_ms;
static bool sdk_again;
#endif
int esp_transport_read(esp_transport_handle_t t, char *buf, int size, int timeout)
{
    if (!injected_reply_ms || !t->base) return original_transport_read(t, buf, size, timeout);
    assert(timeout >= 0);
    if (timeout < injected_reply_ms) { clock_us += timeout * 1000; return 0; }
    clock_us += injected_reply_ms * 1000;
    *buf = 'x';
    return 1;
}
esp_err_t esp_http_client_perform(esp_http_client_handle_t c)
{
    if (fail_tcp || fail_tls_unknown) {
        (void)esp_transport_connect_async(c->config.transport,"192.0.2.42",443,8000);
        return ESP_ERR_HTTP_CONNECT;
    }
    if (change_on_post) ++eth_epoch;
    if (async_steps) {
        assert(esp_transport_connect_async(c->config.transport,"192.0.2.42",443,8000)==0);
        assert(esp_transport_connect_async(c->config.transport,"192.0.2.42",443,8000)==1);
    }
    if (injected_reply_ms) {
        ++delayed_post_calls;
        char byte;
        if (esp_transport_read(c->config.transport, &byte, 1, 8000) != 1) return ESP_ERR_TIMEOUT;
    }
#if CONFIG_CAB_ETHERNET_ONLY
    if (finalize_ms) {
        /* Validated TLS bytes can be parsed in a perform call started before
         * the deadline, then the task resumes after the response deadline. */
        esp_http_client_event_t e = {.event_id = HTTP_EVENT_ON_DATA,
            .user_data = c->config.user_data, .data = "{\"command\":null}", .data_len = 16};
        c->config.event_handler(&e);
        clock_us += finalize_ms * 1000;
        return sdk_again ? ESP_ERR_HTTP_EAGAIN : ESP_OK;
    }
#endif
    return original_perform(c);
}
esp_err_t esp_http_client_set_url(esp_http_client_handle_t c,const char *path)
{ assert(c && path[0]=='/' && path[1]!='/');return ESP_OK; }
esp_err_t esp_http_client_close(esp_http_client_handle_t c) { (void)c;return ESP_OK; }
esp_err_t esp_http_client_open(esp_http_client_handle_t c,int n)
{ assert(n==0);return esp_transport_connect(c->config.transport,"192.0.2.42",443,8000) < 0 ? ESP_FAIL : ESP_OK; }
int esp_http_client_fetch_headers(esp_http_client_handle_t c) { (void)c;return 4; }
int esp_http_client_read(esp_http_client_handle_t c,char *b,int n)
{
    if(read_mode==5){clock_us+=4000000;read_mode=6;return -ESP_ERR_HTTP_EAGAIN;}
    if(read_mode==6)return 2;
    if(read_mode==1)return 0;
    if(read_mode==2){++generation;return 1;}
    if(read_mode==3){++eth_epoch;return 1;}
    if(read_mode==4){int r;do { r=esp_transport_read(c->config.transport,b,n,8000); } while(r>=0);return r;}
    return 0;
}
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
/* Native TLS handshake/cache lifetime has its own real cryptographic fixture.
 * Here observe the production HTTP boundaries for authorization or cert errors. */
static bool resume_cached;
static unsigned resume_exports, resume_resets;
static uint32_t last_tls_generation, last_tls_link;
bool erp_tls_resume_check(const char *host, int port, uint32_t gen, uint32_t link)
{
    assert(host && port == 443);
    if (gen != last_tls_generation || link != last_tls_link) resume_cached = false;
    last_tls_generation=gen; last_tls_link=link;
    return resume_cached;
}
bool erp_tls_resume_offer(esp_transport_handle_t native) { assert(native->base); return resume_cached; }
void erp_tls_resume_detach(esp_transport_handle_t native) { assert(native->base); }
void erp_tls_resume_record(esp_transport_handle_t native, bool offered, const char *host, int port, uint32_t gen, uint32_t link)
{
    assert(native->base && host && port == 443 && gen == generation && link == eth_epoch);
    (void)offered; resume_cached=true; ++resume_exports;
}
void erp_tls_resume_forget(void) { resume_cached=false; ++resume_resets; }
#endif

int main(void)
{
    char response[8]; int status; https_diagnostics_t diag;
    mode=0;
    /* Ethernet candidate while Wi-Fi is active: separate interface and DNS. */
    assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_OK);
    assert(active==NETWORK_WIFI && status==200 && tls_bindings==1 && socket_closed==1);
    active=NETWORK_ETHERNET; expected_interface=1;
    assert(https_post_wifi("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_OK);
    assert(https_post_diagnosed("https://candidate.example/path","{}",NULL,response,sizeof response,&status,&diag)==ESP_OK && diag.connected);
    assert(https_dns_probe("candidate.example",5000)==ESP_OK); /* Wi-Fi even under ETH default */
    expected_interface=3;
    assert(https_post("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_OK);
    /* Active authenticated same-origin calls reuse one client until epoch change or failure.
     * A failed transaction is reported once: rebuilding belongs to the NEXT request. */
#if CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS
    assert(!resume_exports); /* no unauthenticated, Wi-Fi or candidate TLS was cached */
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK);
    assert(resume_exports==1 && resume_cached);
    mode=8;
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK && status==401);
    assert(resume_resets==1 && !resume_cached);
    mode=0;
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK && resume_cached);
    mode=1;
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)!=ESP_OK);
    assert(diag.certificate_flags && !resume_cached && resume_resets==2);
    mode=0;
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK && resume_cached);
    https_release_idle_connection();
    fail_tcp=true;
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)!=ESP_OK);
    assert(diag.tcp_connect_failure && resume_cached);
    fail_tcp=false; fail_tls_unknown=true;
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)!=ESP_OK && !resume_cached);
    fail_tls_unknown=false;
    puts("PASS cache survives known TCP failure and clears on unauthorized, certificate and unknown handshake failures");
#endif
#if CONFIG_CAB_ETHERNET_ONLY
    const char *poll_url="https://candidate.example/api/lockers/gateway/huangpu/poll";
    assert(https_post_observed(poll_url,"{\"ticket\":1}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK);
    fixture_wall_ms+=7;
    assert(https_post_observed(poll_url,"{\"ticket\":1}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK);
    assert(!stamp_active && stamp_writes==2);
    assert(https_post_observed(poll_url,"{}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK);
    assert(https_post_observed("https://candidate.example/api/lockers/gateway/huangpu/result","{\"x\":1}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK);
    fixture_wall_ms=0;
    assert(https_post_observed(poll_url,"{\"ticket\":1}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK);
    assert(!stamp_active && stamp_writes==2);
    https_release_idle_connection();
    puts("PASS timestamp refreshed for each ticket poll; no stale header for result, legacy poll or unset clock");
#endif
    int initial_dns=dns_calls;
    assert(https_post("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
    assert(https_post("https://candidate.example/path-next","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
    assert(dns_calls==initial_dns+1);
    ++generation;
    assert(https_post("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
    assert(dns_calls==initial_dns+2);
    mode=2;
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)!=ESP_OK);
    assert(diag.reused && !strcmp(diag.stage,"http_sdk"));
    assert(dns_calls==initial_dns+2);
    mode=0;
    assert(https_post("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
    assert(dns_calls==initial_dns+3);
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)==ESP_OK);
    assert(diag.reused && !strcmp(diag.stage,"http_complete") && diag.received_bytes==2 && !diag.dns_ms);
    https_release_idle_connection();
    dns_fault=1;
    assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)!=ESP_OK);
    assert(!diag.reused && !strcmp(diag.stage,"dns") && diag.dns_error && diag.dns_ms>=5000);
    dns_fault=0;
    for(dns_fault=1;dns_fault<=7;dns_fault++) {
        clock_us=0;int before=tls_bindings;
        assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)!=ESP_OK);
        assert(before==tls_bindings && active==NETWORK_ETHERNET && clock_us<=5000000);
    }
    dns_fault=0;fail_bind=1;
    assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)!=ESP_OK);fail_bind=0;
    eth_up=false;int before=dns_calls;
    assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_ERR_INVALID_STATE && before==dns_calls);eth_up=true;
    change_on_post=1;
    assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_ERR_INVALID_STATE);change_on_post=0;
    /* All existing continuous I/O deadline cases remain bounded when bound. */
    for(mode=9;mode<=16;mode++) { clock_us=0;assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_ERR_TIMEOUT);assert(clock_us<=20260000); }
#if CONFIG_CAB_ETHERNET_ONLY
    mode = 0;
    for (int backup = 0; backup <= 1; ++backup) {
        https_release_idle_connection();
        dns_fault = backup ? 8 : 0;
        async_steps = 2;
        injected_reply_ms = 45;
        int64_t start = clock_us;
        assert(https_post_observed_until("https://candidate.example/poll","{\"claimRequestId\":\"test\"}",
                "Bearer test",response,sizeof response,&status,&diag,start+7000000) == ESP_OK);
        assert(diag.cold_measured && diag.cold.connect_ms == 140 && diag.cold.first_ms == 45);
        assert(diag.cold.dns_ms[0] == (backup ? 2500 : 250));
        assert(diag.cold.dns_ms[1] == (backup ? 250 : -1));
        assert(clock_us - diag.cold.read_at_us == 45000);
        assert(clock_us - start == (backup ? 2935000 : 435000));
        dns_fault = 0;
        injected_reply_ms = 0;
        assert(https_post_observed_until("https://candidate.example/poll","{\"claimRequestId\":\"test\"}",
                "Bearer test",response,sizeof response,&status,&diag,clock_us+7000000) == ESP_OK);
        assert(diag.reused && !diag.cold_measured); /* retained client cannot reuse a prior timing */
    }
    https_release_idle_connection(); injected_reply_ms = 1800;
    assert(https_post_observed_until("https://candidate.example/poll","{\"claimRequestId\":\"test\"}",
            "Bearer test",response,sizeof response,&status,&diag,clock_us+7000000) == ESP_ERR_TIMEOUT);
    assert(diag.cold_measured && diag.cold.first_ms == -1);
    injected_reply_ms = 0;
    puts("PASS real C cold DNS primary/fallback, async TCP+TLS, decrypted first byte, timeout and reused-handle isolation");
    /* Reproduce the recorded 200, 16 bytes, 1511 ms shape and its controls.
     * The exact SDK return/completeness are known in this fixture only. */
    {
        const struct { int finish_ms, mock_mode; bool again, hard_limit, should_accept; } cases[] = {
            {12, 0, false, false, true}, {12, 6, false, false, false},
            {12, 0, true, false, false}, {22, 0, false, false, false},
            {12, 0, false, true, false}, {12, 8, false, false, false},
        };
        for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
            char full_body[32];
            mode = 0;
            https_release_idle_connection();
            assert(https_post("https://candidate.example/path", "{}", "Bearer test",
                              full_body, sizeof full_body, &status) == ESP_OK);
            mode = cases[i].mock_mode; injected_reply_ms = 1499; finalize_ms = cases[i].finish_ms;
            delayed_post_calls = 0; sdk_again = cases[i].again;
            int64_t begin = clock_us;
            esp_err_t rv = https_post_observed_until("https://candidate.example/poll",
                "{\"claimRequestId\":\"test\"}", "Bearer test", full_body, sizeof full_body,
                &status, &diag, begin + (cases[i].hard_limit ? 1505000 : 7000000));
            injected_reply_ms = 0; finalize_ms = 0; sdk_again = false; mode = 0;
            printf("late-response fixture %u: duration=%lldms status=%d bytes=%u calls=%d accepted=%d\n",
                   i, (long long)((clock_us-begin)/1000), status, (unsigned)diag.received_bytes,
                   delayed_post_calls, rv == ESP_OK);
            assert((rv == ESP_OK) == cases[i].should_accept && diag.complete_at_edge == cases[i].should_accept);
            assert(delayed_post_calls == 1 && diag.reused && diag.received_bytes == 16);
            int dns_before_next = dns_calls;
            assert(https_post("https://candidate.example/path", "{}", "Bearer test",
                              full_body, sizeof full_body, &status) == ESP_OK);
            assert(dns_calls == dns_before_next + (rv != ESP_OK));
        }
    }
    /* Delays at the real deadline decorator; only the SDK socket is fake. */
    for (unsigned cold = 0; cold <= 1; ++cold) {
        for (unsigned i = 0; i < 3; ++i) {
            mode = 0;
            https_release_idle_connection();
            if (!cold) assert(https_post("https://candidate.example/path", "{}", "Bearer test",
                                         response, sizeof response, &status) == ESP_OK);
            injected_reply_ms = i == 2 ? 2100 : 1800;
            delayed_post_calls = 0;
            bool result = i != 1;
            esp_err_t observed = https_post_observed(result ? "https://candidate.example/result" :
                         "https://candidate.example/poll", result ? "{\"outcome\":\"accepted\"}" :
                         "{\"claimRequestId\":\"test\"}", "Bearer test",
                         response, sizeof response, &status, &diag);
            injected_reply_ms = 0;
            assert(observed == (i == 0 ? ESP_OK : ESP_ERR_TIMEOUT));
            assert(delayed_post_calls == 1 && diag.reused == !cold);
        }
    }
    puts("PASS actual warm/cold HTTPS: a RESULT reply at 1800ms needs one POST; RESULT at 2100ms and POLL at 1800ms time out");
    const char *operations[] = {"poll", "result", "events", "manifest"};
    for (unsigned i=0;i<4;i++) {
        char url[80]; snprintf(url,sizeof url,"https://candidate.example/%s",operations[i]);
        mode=0;
        assert(https_post("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
        mode=10; clock_us=0;
        assert(https_post_observed(url,"{\"claimRequestId\":\"test\"}","Bearer test",response,sizeof response,&status,&diag)==ESP_ERR_TIMEOUT);
        int64_t expected = i == 0 ? 1500000 : i == 1 ? 2000000 : 2500000;
        assert(diag.reused && !strcmp(diag.stage,"read") && clock_us>=expected && clock_us<=expected+1000000);
        clock_us=0;
        /* Cold connection in the mock expects /path; fresh generic requests use the same deadline. */
        assert(https_post_observed("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status,&diag)==ESP_ERR_TIMEOUT);
        assert(!diag.reused && clock_us>=8000000 && clock_us<=9260000);
    }
    /* A new connection can take 3s to handshake. Its first application
     * read starts the shorter business clock; total still cannot exceed 8s. */
    mode=17; clock_us=0;
    assert(https_post_observed("https://candidate.example/poll","{\"claimRequestId\":\"test\"}",
           "Bearer test",response,sizeof response,&status,&diag)==ESP_ERR_TIMEOUT);
    assert(!diag.reused && !strcmp(diag.stage,"read") && clock_us==4750000);
    /* A nearly spent 7s retry chain only permits its remaining 400ms,
     * even on a cached socket. A cold DNS attempt also obeys the last 400ms. */
    mode=0;
    assert(https_post("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
    int64_t began=clock_us;
    mode=18;
    assert(https_post_observed_until("https://candidate.example/poll","{\"claimRequestId\":\"test\"}",
        "Bearer test",response,sizeof response,&status,&diag,began+400000)==ESP_ERR_TIMEOUT);
    assert(diag.reused && clock_us-began==400000);
    dns_fault=1;began=clock_us;
    assert(https_post_observed_until("https://candidate.example/poll","{\"claimRequestId\":\"test\"}",
        "Bearer test",response,sizeof response,&status,&diag,began+400000)!=ESP_OK);
    assert(!diag.reused && !strcmp(diag.stage,"dns") && clock_us-began<=500000);
    dns_fault=0;
    int before_nodelay=nodelay_calls;
    deadline_transport_t socket_case={.deadline=clock_us+20000000,.bound=true};
    assert(native_capture(NETWORK_ETHERNET,&socket_case.binding)==ESP_OK);
    esp_transport_handle_t native=deadline_create(&socket_case,"candidate.example");
    assert(deadline_connect(native,"192.0.2.42",443,8000)==0);
    assert(deadline_async(native,"192.0.2.42",443,8000)==1);
    assert(nodelay_calls==before_nodelay+2);
    esp_transport_destroy(native);
    for (mode = 9; mode <= 16; ++mode) {
        clock_us = 0;
        assert(https_post_observed("https://candidate.example/path", "{}", "Bearer test", response, sizeof response, &status,&diag) == ESP_ERR_TIMEOUT);
        static const char *const stages[] = {"http_sdk","read","read","write","wait_read","wait_write","connect_tls","connect_tls"};
        assert(!strcmp(diag.stage,stages[mode-9]));
        /* The SDK fake advances five seconds in a single EAGAIN call in
         * mode 9. Other modes advance one second per native callback. */
        assert(clock_us >= 8000000 && clock_us <= (mode == 9 ? 10260000 : 9260000));
    }
#endif
    mode=0;
    ota_transport_t t=https_ota_transport();char b[8];
    for(read_mode=0;read_mode<=4;read_mode++) {
        clock_us=0;void *s=NULL;
        assert(t.open(NULL,"https://candidate.example/path",&s)==ESP_OK && s && t.valid(s));
        if(read_mode==1)mode=6; /* EOF without complete content is not success */
        int got=t.read(s,b,sizeof b);
        assert(read_mode==0 ? got==0 : got<0);
        if(read_mode==4)assert(clock_us<=30750000); /* 30s read budget plus bounded DNS and fake clock step */
        mode=0;t.close(s);
    }
    void *resumed=NULL;clock_us=0;read_mode=5;
    assert(t.open(NULL,"https://candidate.example/path",&resumed)==ESP_OK);
    assert(t.read(resumed,b,sizeof b)==2 && t.valid(resumed));
    t.close(resumed);
    void *s=NULL;clock_us=0;read_mode=0;assert(t.open(NULL,"https://candidate.example/path",&s)==ESP_OK);
    clock_us=900000000;assert(!t.valid(s) && t.read(s,b,sizeof b)<0);t.close(s);
    /* Wi-Fi OTA uses the same selected binding, never an Ethernet default. */
    active=NETWORK_WIFI;expected_interface=1;clock_us=0;
    assert(t.open(NULL,"https://candidate.example/path",&s)==ESP_OK && t.valid(s));t.close(s);
    /* Positive compressed CNAME chain and loop rejection in the real parser. */
    unsigned char question[]={0xab,0xcd,1,0,0,1,0,0,0,0,0,0,1,'a',0,0,1,0,1};
    unsigned char answer[64];memcpy(answer,question,sizeof question);answer[2]=0x81;answer[3]=0x80;answer[7]=2;
    unsigned char records[]={0xc0,12,0,5,0,1,0,0,0,1,0,3,1,'b',0,0xc0,31,0,1,0,1,0,0,0,1,0,4,192,0,2,42};
    memcpy(answer+sizeof question,records,sizeof records);char resolved[48];
    assert(native_dns_answer(answer,sizeof question+sizeof records,question,sizeof question,resolved)==ESP_OK && !strcmp(resolved,"192.0.2.42"));
    answer[31]=0xc0;answer[32]=31;
    assert(native_dns_answer(answer,sizeof question+sizeof records,question,sizeof question,resolved)!=ESP_OK);
    /* Malformed DNS compression fuzz under ASan/UBSan; bounded loops only. */
    unsigned char q[32]={0},p[512];char address[48];q[5]=1;q[12]=1;q[13]='a';q[15]=0;q[16]=1;q[18]=1;
    for(unsigned i=0;i<4096;i++){
        for(unsigned j=0;j<sizeof p;j++)p[j]=(unsigned char)(i*31+j*17);
        memcpy(p,q,19);p[2]=0x81;p[3]=0x80;p[7]=(unsigned char)(i%18);
        (void)native_dns_answer(p,i%513,q,19,address);
    }
    puts("native HTTPS production C ASan/UBSan PASS: selected DNS server + UDP/TLS interface, original hostname/Host/CA, candidate isolation, TC/ID/question/owner/timeouts/no fallback, epoch invalidation, decorator 20s, Ethernet OTA generation/epoch/short EOF/15min/30s idle and delayed TLS progress");
    return 0;
}
