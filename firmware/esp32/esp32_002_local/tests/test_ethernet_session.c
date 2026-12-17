/* Include and execute the entire original regression unmodified. The only
 * replacements are I/O/RNG boundaries, never the production state machine. */
#define main original_network_main
#define https_post base_native_post
#define runtime_random_fill base_random_fill
#include "test_network_session.c"
#undef main
#undef https_post
#undef runtime_random_fill
#include "erp_https.h"
#include "ethernet_link.h"

struct esp_netif_obj { unsigned tag; };
static esp_netif_t native_sta={1}, native_eth={2};
static esp_netif_t *native_default_netif=&native_sta;
static unsigned native_restores;
esp_netif_t *esp_netif_get_default_netif(void) { return native_default_netif; }
esp_err_t esp_netif_set_default_netif(esp_netif_t *netif)
{ assert(netif);++native_restores;native_default_netif=netif;return ESP_OK; }
static uint32_t eth;
static unsigned eth_calls, eth_hello, eth_report, wifi_native_calls, default_eth, default_wifi;
static unsigned random_countdown;
static unsigned fault, report_generation;
static bool eth_default_fail, default_replace_eth, default_drop_eth, default_change_generation, eth_transport_fail;
static bool wifi_default_fail, wifi_default_fail_after_swap, default_replace_wifi, default_drop_wifi, wifi_default_change_generation;
static unsigned wifi_fault, wifi_hello, wifi_report;
static char prior_wifi_report[1536];
static char candidate_nonce[33], candidate_request[33];
enum { NONE, HELLO_TIMEOUT, REPORT_TIMEOUT, HELLO_BAD_ACK, REPORT_BAD_ACK,
       HELLO_EPOCH, REPORT_EPOCH, REPORT_DROP, REPORT_GENERATION };
uint32_t ethernet_link_session(void) { return eth; }
uint32_t ethernet_link_session_locked(void) { return eth; }
void ethernet_link_session_lock(void) {}
void ethernet_link_session_unlock(void) {}
esp_err_t ethernet_link_make_default(void)
{
    ++default_eth;
    if (!eth_default_fail) native_default_netif=&native_eth;
    if (default_replace_eth) ++eth;
    if (default_drop_eth) eth=0;
    if (default_change_generation) network_manager_invalidate();
    return eth_default_fail ? ESP_FAIL : ESP_OK;
}
esp_err_t wifi_link_make_default(void)
{
    ++default_wifi;
    if (!wifi_default_fail) native_default_netif=&native_sta;
    if (default_replace_wifi) ++wifi;
    if (default_drop_wifi) wifi=0;
    if (wifi_default_change_generation) network_manager_invalidate();
    return wifi_default_fail || wifi_default_fail_after_swap ? ESP_FAIL : ESP_OK;
}
esp_err_t runtime_random_fill(void *p,size_t n)
{
    if (random_countdown && !--random_countdown) return ESP_FAIL;
    return base_random_fill(p,n);
}
esp_err_t https_post_wifi(const char *u,const char *j,const char *a,char *r,size_t n,int *s)
{
    ++wifi_native_calls;
    bool candidate=network_manager_transport()==NETWORK_CELLULAR;
    bool hello=candidate && strstr(u,"/session/bootstrap"), report=candidate && strstr(u,"/session/ready");
    if (hello) ++wifi_hello;
    if (report) ++wifi_report;
    if ((hello && wifi_fault==HELLO_TIMEOUT) || (report && wifi_fault==REPORT_TIMEOUT)) return ESP_ERR_TIMEOUT;
    esp_err_t e=base_native_post(u,j,a,r,n,s);
    if (e==ESP_OK && (hello || report)) {
        if ((hello && wifi_fault==HELLO_BAD_ACK) || (report && wifi_fault==REPORT_BAD_ACK)) {
            cJSON *ack=cJSON_Parse(r);assert(ack);
            cJSON_ReplaceItemInObjectCaseSensitive(ack,"requestId",cJSON_CreateString("late-request"));
            char *text=cJSON_PrintUnformatted(ack);assert(strlen(text)<n);strcpy(r,text);free(text);cJSON_Delete(ack);
        }
        if (report && wifi_fault==9) {assert(prior_wifi_report[0]);assert(strlen(prior_wifi_report)<n);strcpy(r,prior_wifi_report);}
        else if (report) {assert(strlen(r)<sizeof prior_wifi_report);strcpy(prior_wifi_report,r);}
        if ((hello && wifi_fault==HELLO_EPOCH) || (report && wifi_fault==REPORT_EPOCH)) ++wifi;
        if (report && wifi_fault==REPORT_DROP) wifi=0;
        if (report && wifi_fault==REPORT_GENERATION) network_manager_invalidate();
    }
    return e;
}
esp_err_t https_post_ethernet(const char *u,const char *j,const char *a,char *r,size_t n,int *s)
{
    ++eth_calls;
    if (eth_transport_fail) return ESP_ERR_TIMEOUT;
    bool hello=strstr(u,"/session/bootstrap")!=NULL, report=strstr(u,"/session/ready")!=NULL;
    if (hello) ++eth_hello;
    if (report) ++eth_report;
    if (hello || report) {
        cJSON *b=cJSON_Parse(j);assert(b);
        unsigned g=(unsigned)cJSON_GetObjectItemCaseSensitive(b,"generation")->valuedouble;
        const char *nonce=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b,"sessionNonce"));
        const char *request=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b,"requestId"));
        if (network_manager_transport()!=NETWORK_ETHERNET) assert(g==network_manager_generation()+1);
        else assert(g==network_manager_generation());
        if (hello) {strcpy(candidate_nonce,nonce);strcpy(candidate_request,request);}
        else {
            assert(!strcmp(candidate_nonce,nonce) && strcmp(candidate_request,request));
            report_generation=g;
            assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(b,"status"),"transport")),"ethernet"));
        }
        cJSON_Delete(b);
        if ((hello && fault==HELLO_TIMEOUT) || (report && fault==REPORT_TIMEOUT)) return ESP_ERR_TIMEOUT;
    }
    bool saved=fail_wifi;fail_wifi=false;
    esp_err_t e=base_native_post(u,j,a,r,n,s);fail_wifi=saved;
    if (hello || report) {
        cJSON *ack=cJSON_Parse(r);assert(ack);
        cJSON_ReplaceItemInObjectCaseSensitive(ack,"sessionId",cJSON_CreateString("ethernet-session"));
        if ((hello && fault==HELLO_BAD_ACK) || (report && fault==REPORT_BAD_ACK))
            cJSON_ReplaceItemInObjectCaseSensitive(ack,"requestId",cJSON_CreateString("late-request"));
        char *text=cJSON_PrintUnformatted(ack);assert(strlen(text)<n);strcpy(r,text);free(text);cJSON_Delete(ack);
    }
    if ((hello && fault==HELLO_EPOCH) || (report && fault==REPORT_EPOCH)) ++eth;
    if (report && fault==REPORT_DROP) eth=0;
    if (report && fault==REPORT_GENERATION) network_manager_invalidate();
    return e;
}
void https_release_idle_connection(void) {}
esp_err_t https_post(const char *u,const char *j,const char *a,char *r,size_t n,int *s)
{
    return network_manager_transport()==NETWORK_ETHERNET ? https_post_ethernet(u,j,a,r,n,s) : https_post_wifi(u,j,a,r,n,s);
}
esp_err_t https_post_diagnosed(const char *u,const char *j,const char *a,char *r,size_t n,int *s,https_diagnostics_t *d)
{
    (void)u;(void)j;(void)a;(void)r;(void)n;(void)s;(void)d;
    assert(!"Provisioning path must not run in Ethernet network regression");return ESP_FAIL;
}
static void clear_faults(void)
{
    fault=NONE;wifi_fault=NONE;random_countdown=0;fail_rng=false;fail_wifi=false;bad_ack=false;
    wifi_default_fail=wifi_default_fail_after_swap=default_replace_wifi=default_drop_wifi=wifi_default_change_generation=false;
    corrupt_nonce=corrupt_request=0;change_during_post=false;event_wrong_ack=false;
    eth_default_fail=default_replace_eth=default_drop_eth=default_change_generation=eth_transport_fail=false;
}
static void lower_ready(bool cellular)
{
    static uint32_t next_wifi=100000;
    clear_faults();eth=0;set_cell_up(false);wifi=++next_wifi;protocol=1;lease_ms=120000;
    network_manager_set_cell_transport(cell_post);network_manager_refresh();
    assert(server_session_init()==ESP_OK);handshake();
    if (cellular) {wifi=0;set_cell_up(true);network_manager_refresh();handshake();}
    assert(network_manager_transport()==(cellular?NETWORK_CELLULAR:NETWORK_WIFI));
    assert(server_session_ready());
}
static erp_gateway_command_t current_command(void)
{
    erp_gateway_command_t c;bool present;
    assert(erp_gateway_poll(&c,&present)==ESP_OK && present && authorized(&c));return c;
}
static void unchanged(uint32_t g,const char *id,const erp_gateway_command_t *c,network_transport_t route)
{
    assert(network_manager_generation()==g && server_session_generation()==g);
    assert(network_manager_transport()==route && !strcmp(id,server_session_id()));
    assert(server_session_ready() && authorized(c));
    unsigned deletes=event_deletes;event_wrong_ack=true;
    assert(telemetry_upload_one()==ESP_ERR_INVALID_RESPONSE && event_deletes==deletes);
    event_wrong_ack=false;assert(telemetry_upload_one()==ESP_OK && event_deletes==deletes+1);
}
static void failure_matrix(void)
{
    for (unsigned cell=0;cell<2;++cell) for (unsigned mode=1;mode<=12;++mode) {
        lower_ready(cell);erp_gateway_command_t c=current_command();uint32_t g=network_manager_generation();
        char id[65];strcpy(id,server_session_id());unsigned h=eth_hello,r=eth_report;
        eth=100+mode;network_manager_refresh();
        if (mode<=8) fault=mode;
        if (mode>=9 && mode<=11) random_countdown=mode-8; /* nonce,HELLO request,REPORT request */
        if (mode==12) eth_default_fail=true;
        esp_err_t result=server_session_tick(false,false,false);
        if (mode!=REPORT_GENERATION) assert(result==ESP_OK);
        /* REPORT_GENERATION models genuine active invalidation, not a candidate
         * failure: it must revoke, never revive through a late candidate ACK. */
        if (mode==REPORT_GENERATION) {assert(!server_session_command_allowed(g) && !authorized(&c));continue;}
        unchanged(g,id,&c,cell?NETWORK_CELLULAR:NETWORK_WIFI);
        if (mode==HELLO_TIMEOUT || mode==HELLO_BAD_ACK || mode==HELLO_EPOCH) assert(eth_hello==h+1 && eth_report==r);
        if (mode==REPORT_TIMEOUT || mode==REPORT_BAD_ACK || mode==REPORT_EPOCH || mode==REPORT_DROP || mode==12) assert(eth_hello==h+1 && eth_report==r+1);
        if (mode==9) assert(eth_hello==h && eth_report==r);
    }
    puts("PASS Ethernet candidate HELLO/REPORT timeout,wrongACK,rawRNG1/2/3,epoch/drop,default-failure preserve WiFi/cell authorization+exact eventACK; genuine base invalidation rejects lateACK");
}
static void promotion_setter_races(void)
{
    for (unsigned cell=0;cell<2;++cell) for (unsigned drop=0;drop<2;++drop) {
        lower_ready(cell);erp_gateway_command_t c=current_command();uint32_t g=network_manager_generation();
        char id[65];strcpy(id,server_session_id());eth=800+cell;network_manager_refresh();
        esp_netif_t *previous=native_default_netif;
        default_replace_eth=!drop;default_drop_eth=drop;
        assert(server_session_tick(false,false,false)==ESP_OK);
        unchanged(g,id,&c,cell?NETWORK_CELLULAR:NETWORK_WIFI);
        assert(native_default_netif==previous); /* Cellular is not a native netif. */
    }
    lower_ready(true);erp_gateway_command_t old=current_command();uint32_t cell_generation=network_manager_generation();
    char cell_id[65];strcpy(cell_id,server_session_id());eth=840;network_manager_refresh();
    native_default_netif=NULL;unsigned before_set=default_eth;
    assert(server_session_tick(false,false,false)==ESP_OK);
    unchanged(cell_generation,cell_id,&old,NETWORK_CELLULAR);
    assert(native_default_netif==NULL && default_eth==before_set);
    lower_ready(false);uint32_t g=network_manager_generation();eth=850;network_manager_refresh();
    unsigned restored=native_restores;default_change_generation=true;
    (void)server_session_tick(false,false,false);
    assert(!server_session_command_allowed(g) && network_manager_transport()==NETWORK_WIFI && native_restores>restored && native_default_netif==&native_sta);
    puts("PASS default setter epoch race rejects stale candidate; generation CAS race restores lower default and never revives old authorization");
}
static void promotion_and_dispatch(void)
{
    for (unsigned cell=0;cell<2;++cell) {
        lower_ready(cell);erp_gateway_command_t old=current_command();uint32_t g=network_manager_generation();
        unsigned h=eth_hello,r=eth_report,d=default_eth;eth=900+cell;network_manager_refresh();
        assert(network_manager_generation()==g && server_session_ready());
        assert(server_session_tick(false,false,false)==ESP_OK);
        assert(eth_hello==h+1 && eth_report==r+1 && default_eth==d+1);
        assert(network_manager_transport()==NETWORK_ETHERNET && network_manager_generation()==g+1);
        assert(report_generation==g+1 && server_session_generation()==g+1 && server_session_ready());
        assert(!strcmp(server_session_id(),"ethernet-session") && !authorized(&old));
        assert(server_session_tick(false,false,false)==ESP_OK && eth_hello==h+1 && eth_report==r+1); /* no third handshake */
        unsigned e=eth_calls;unsigned deletes=event_deletes;
        assert(telemetry_upload_one()==ESP_OK && event_deletes==deletes+1 && eth_calls==e+1);
        g=network_manager_generation();++wifi;network_manager_refresh();
        assert(network_manager_generation()==g && server_session_ready()); /* unused WiFi epoch */
        ++eth;assert(!server_session_command_allowed(g)); /* stale eth before refresh */
        network_manager_refresh();assert(!network_manager_is_current(g));
    }
    puts("PASS Ethernet twoACK promotion prospective generation+1,direct session adoption,no third handshake,exact event native dispatch,unused WiFi epoch preserved,used Ethernet replacement invalidates");
}
static void telemetry_four_values(void)
{
    const network_transport_t links[]={NETWORK_NONE,NETWORK_WIFI,NETWORK_CELLULAR,NETWORK_ETHERNET};
    const char *names[]={"none","wifi","cellular","ethernet"};
    assert(NETWORK_NONE==0 && NETWORK_WIFI==1 && NETWORK_CELLULAR==2 && NETWORK_ETHERNET==3);
    assert(NETWORK_RECOVERING==8 && NETWORK_ETHERNET_ONLINE==9);
    for (unsigned i=0;i<4;++i) {
        char text[1536];assert(telemetry_snapshot(text,sizeof text,links[i])==ESP_OK);
        cJSON *j=cJSON_Parse(text);assert(j);
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,"transport")),names[i]));
        if (i==0 || i==3) assert(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(j,"rssiDbm")));
        cJSON_Delete(j);
    }
    char text[1536];assert(telemetry_snapshot(text,sizeof text,(network_transport_t)99)==ESP_ERR_INVALID_ARG);
    puts("PASS actual telemetry four exact values,unknown rejected,none/ethernet RSSI null,all legacy numeric enums stable");
}
static void backoff(void)
{
    static const int64_t delays[]={1000000,2000000,4000000,8000000,16000000,32000000,60000000,60000000};
    lower_ready(false);eth=1200;network_manager_refresh();fault=HELLO_TIMEOUT;
    for (unsigned i=0;i<sizeof delays/sizeof delays[0];++i) {
        unsigned h=eth_hello;
        assert(server_session_tick(false,false,false)==ESP_OK);assert(eth_hello==h+1);
        now_us+=delays[i]-1;network_manager_refresh();assert(!network_manager_ethernet_recovery_due());
        assert(server_session_tick(false,false,false)==ESP_OK && eth_hello==h+1);
        ++now_us;network_manager_refresh();assert(network_manager_ethernet_recovery_due());
    }
    puts("PASS independent Ethernet backoff 1/2/4/8/16/32/60/60 seconds exact deadlines");
}
static void independent_clocks_and_no_retry(void)
{
    lower_ready(true);wifi=170001;network_manager_refresh();
    int64_t start=now_us;eth=2000;fault=HELLO_TIMEOUT;network_manager_refresh();
    uint32_t g=network_manager_generation();assert(server_session_tick(false,false,false)==ESP_OK);
    now_us+=1000000;assert(server_session_tick(false,false,false)==ESP_OK);
    advance_cell_time(start+59999999-now_us);network_manager_refresh();
    assert(!network_manager_wifi_recovery_due() && network_manager_generation()==g && server_session_ready());
    ++now_us;network_manager_refresh();assert(network_manager_wifi_recovery_due());
    lower_ready(false);set_cell_up(true);network_manager_refresh();fail_wifi=true;
    char response[64];int status;
    assert(network_manager_post("https://example.com/x","{}","Bearer secret",response,sizeof response,&status)==ESP_ERR_TIMEOUT);
    assert(network_manager_transport()==NETWORK_CELLULAR);handshake();fail_wifi=false;
    eth=2100;fault=HELLO_TIMEOUT;network_manager_refresh();
    assert(server_session_tick(false,false,false)==ESP_OK);
    now_us+=999999;eth=0;set_cell_up(false);network_manager_refresh();
    assert(network_manager_transport()==NETWORK_NONE);
    ++now_us;network_manager_refresh();assert(network_manager_transport()==NETWORK_WIFI);
    lower_ready(false);eth=2200;network_manager_refresh();assert(server_session_tick(false,false,false)==ESP_OK);
    assert(network_manager_transport()==NETWORK_ETHERNET && server_session_ready());
    unsigned e=eth_calls,w=wifi_native_calls,c=cell_calls,deletes=event_deletes;
    g=server_session_generation();eth_transport_fail=true;
    assert(telemetry_upload_one()==ESP_ERR_TIMEOUT);
    assert(eth_calls==e+1 && wifi_native_calls==w && cell_calls==c && event_deletes==deletes);
    assert(network_manager_transport()==NETWORK_WIFI && !server_session_command_allowed(g));
    puts("PASS Ethernet failures leave cellular60s and WiFi1s clocks exact; active Ethernet event timeout dispatches once,no fallback replay,no journal deletion");
}
static void startup_fallback(void)
{
    lower_ready(false);uint32_t g=network_manager_generation();eth=0;
    network_manager_refresh();assert(network_manager_generation()==g && server_session_ready()); /* link/noDHCP exposes epoch0 */
    eth=1300;network_manager_invalidate();network_manager_refresh();
    assert(network_manager_transport()==NETWORK_ETHERNET);handshake();
    erp_gateway_command_t c=current_command();eth=0;
    assert(!authorized(&c));network_manager_refresh();assert(network_manager_transport()==NETWORK_WIFI);handshake();
    eth=1400;assert(server_session_tick(false,false,false)==ESP_OK);assert(network_manager_transport()==NETWORK_ETHERNET);
    set_cell_up(true);wifi=0;eth=0;network_manager_refresh();
    assert(network_manager_transport()==NETWORK_CELLULAR);handshake();
    puts("PASS noIP does not preempt,no active prefers Ethernet,active Ethernet loss falls back WiFi then cellular");
}
/* Start with a real authenticated Ethernet default. Cellular has no native
 * netif, so losing Ethernet must leave that actual pointer captured for rollback. */
static void ethernet_to_cell(void)
{
    lower_ready(false);eth=3000;network_manager_refresh();
    assert(server_session_tick(false,false,false)==ESP_OK);
    assert(network_manager_transport()==NETWORK_ETHERNET && server_session_ready());
    assert(native_default_netif==&native_eth);
    unsigned setters=default_wifi;uint32_t base=network_manager_generation();
    assert(!network_manager_confirm_wifi_recovery(base,wifi)); /* Never ETH -> WiFi. */
    assert(default_wifi==setters && network_manager_generation()==base && server_session_ready());
    eth=0;wifi=0;set_cell_up(true);network_manager_refresh();handshake();
    assert(network_manager_transport()==NETWORK_CELLULAR && native_default_netif==&native_eth);
    wifi=300001;network_manager_refresh();
    uint32_t g=network_manager_generation();unsigned calls=wifi_native_calls;
    advance_cell_time(59999999);network_manager_refresh();
    assert(!network_manager_wifi_recovery_due());
    assert(server_session_tick(false,false,false)==ESP_OK && wifi_native_calls==calls);
    assert(network_manager_generation()==g && server_session_ready());
    ++now_us;network_manager_refresh();assert(network_manager_wifi_recovery_due());
}
static void wifi_native_recovery(void)
{
    ethernet_to_cell();erp_gateway_command_t old=current_command();
    uint32_t g=network_manager_generation();unsigned setters=default_wifi;
    unsigned calls=wifi_native_calls;
    assert(server_session_tick(false,false,false)==ESP_OK);
    assert(network_manager_transport()==NETWORK_WIFI && network_manager_generation()==g+1);
    /* Two candidate ACKs then the existing new-generation active HELLO. */
    assert(wifi_native_calls==calls+3 && !server_session_ready() && !authorized(&old));
    assert(default_wifi==setters+1 && native_default_netif==&native_sta);
    assert(server_session_tick(false,false,false)==ESP_OK && server_session_ready());
    puts("PASS ETHdefault->ETHloss->Cell->exact60s WiFi twoACK->STAdefault; original fresh-generation active handshake preserved");
}
static void wifi_recovery_failures(void)
{
    for (unsigned mode=1;mode<=18;++mode) {
        ethernet_to_cell();erp_gateway_command_t c=current_command();uint32_t g=network_manager_generation();
        char id[65];strcpy(id,server_session_id());
        unsigned setters=default_wifi, restores=native_restores,h=wifi_hello,r=wifi_report;
        esp_netif_t *previous=native_default_netif;
        if (mode<=9) wifi_fault=mode; /* 9 replays a real prior candidate REPORT ACK */
        if (mode>=10 && mode<=12) random_countdown=mode-9;
        if (mode==13) wifi_default_fail=true;
        if (mode==14) wifi_default_fail_after_swap=true;
        if (mode==15) default_replace_wifi=true;
        if (mode==16) default_drop_wifi=true;
        if (mode==17) wifi_default_change_generation=true;
        if (mode==18) native_default_netif=previous=NULL;
        (void)server_session_tick(false,false,false);
        assert(network_manager_transport()==NETWORK_CELLULAR && native_default_netif==previous);
        if (mode==REPORT_GENERATION || mode==17) {
            assert(network_manager_generation()!=g && !server_session_command_allowed(g) && !authorized(&c));
            /* Failure must not reset the old active object to the new generation. */
            assert(server_session_generation()==g && !strcmp(server_session_id(),id));
        } else unchanged(g,id,&c,NETWORK_CELLULAR);
        if (mode>=13 && mode<=17)
            assert(default_wifi==setters+1 && native_restores==restores+(mode!=13));
        else assert(default_wifi==setters);
        if (mode==HELLO_TIMEOUT || mode==HELLO_BAD_ACK || mode==HELLO_EPOCH) assert(wifi_hello==h+1 && wifi_report==r);
        if (mode==10) assert(wifi_hello==h && wifi_report==r);
        if (mode==11) assert(wifi_hello==h && wifi_report==r);
        if (mode==12) assert(wifi_hello==h+1 && wifi_report==r);
        /* Failed probes keep the exact existing 60s clock; an epoch change or
         * candidate RNG failure cannot expedite another recovery attempt. */
        clear_faults();wifi=300001;network_manager_refresh();
        assert(!network_manager_wifi_recovery_due());
        advance_cell_time(59999999);assert(!network_manager_wifi_recovery_due());
        ++now_us;assert(network_manager_wifi_recovery_due());
    }
    puts("PASS WiFi candidate timeout/wrongACK/real lateACK/rawRNG1/2/3/epoch/drop/default failure/nullNative preserve valid Cell + exact eventACK +60s; postsetter rollback restores captured Ethernet pointer; genuine base invalidation never revives old authorization or resets active");
}
#ifdef LEASE_RETRY_HOST_TEST
#define main existing_session_tests
#endif
int main(void)
{
    assert(original_network_main()==0); /* 10000 cycles + original exact WiFi/cell clocks */
    wifi_native_recovery();wifi_recovery_failures();telemetry_four_values();failure_matrix();promotion_setter_races();promotion_and_dispatch();backoff();independent_clocks_and_no_retry();startup_fallback();
    puts("PASS all real C Ethernet/network/session/gateway/telemetry regressions");return 0;
}
