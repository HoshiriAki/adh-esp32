/* Compile the unmodified production translation unit against SDK boundary mocks.
 * Deterministic event queue delivers events through the actual registered handler. */
#include "test_provision_wifi_stubs.h"
#include "wifi_link.c"
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>

static jmp_buf reconnect_exit;
static bool run_reconnect_once;
static network_transport_t active_route;
static unsigned network_invalidations;
network_transport_t network_manager_transport(void) { return active_route; }
void network_manager_invalidate(void) { ++network_invalidations; }
void network_manager_wifi_changed_locked(void)
{
    if (active_route != NETWORK_CELLULAR && active_route != NETWORK_ETHERNET) network_manager_invalidate();
}

esp_event_base_t WIFI_EVENT = "wifi", IP_EVENT = "ip";
static esp_netif_t sta_stub, ap_stub;
static struct { uint32_t bits; } group;
static int mutex_stub, owner_id;
static bool random_active, random_transition, ps_awake, rf, have_creds, scan_pending;
static int64_t now_us;
static int mode, connects, journal, led, netifs, tasks, scan_lists;
static int fail_start, fail_stop, fail_ps, fail_config, fail_records, fail_register;
static bool fence_fail, scan_timeout;
static wifi_config_t config;
static wifi_ap_record_t current_ap;
static unsigned scenario, step;
static void (*handler)(void *,esp_event_base_t,int32_t,void *);
static void emit(esp_event_base_t base,int32_t id,void *data) { handler(NULL,base,id,data); }
static void association(void)
{
    wifi_event_sta_connected_t ev = {0};
    ev.ssid_len = (uint8_t)strlen(candidate_ssid);
    memcpy(ev.ssid,candidate_ssid,ev.ssid_len);
    memset(ev.bssid,0x77,6);
    memcpy(current_ap.bssid,ev.bssid,6);
    emit(WIFI_EVENT,WIFI_EVENT_STA_CONNECTED,&ev);
}
static void got_ip(bool valid)
{
    ip_event_got_ip_t ev = {.esp_netif = &sta_stub};
    IP4_ADDR(&ev.ip_info.ip,192,168,1,valid ? 20 : 0);
    IP4_ADDR(&ev.ip_info.netmask,255,255,255,0);
    sta_stub.ip = ev.ip_info;
    emit(IP_EVENT,IP_EVENT_STA_GOT_IP,&ev);
}
EventGroupHandle_t xEventGroupCreate(void) { return (EventGroupHandle_t)&group; }
EventBits_t xEventGroupClearBits(EventGroupHandle_t g,EventBits_t b) { uint32_t old=g->bits; g->bits&=~b; return old; }
EventBits_t xEventGroupSetBits(EventGroupHandle_t g,EventBits_t b) { return g->bits|=b; }
EventBits_t xEventGroupGetBits(EventGroupHandle_t g) { return g->bits; }
EventBits_t xEventGroupWaitBits(EventGroupHandle_t g,EventBits_t b,int clear,int all,TickType_t ticks)
{
    (void)all;
    if (!(g->bits & b) && b == scan_done && scan_pending && !scan_timeout) {
        scan_pending=false; emit(WIFI_EVENT,WIFI_EVENT_SCAN_DONE,NULL);
    }
    if (!(g->bits & b) && b == setup_changed && candidate_live) {
        ++step;
        if (scenario == 1 || scenario == 2) {
            wifi_event_sta_disconnected_t ev = {.reason = scenario==1 ? WIFI_REASON_AUTH_FAIL : WIFI_REASON_NO_AP_FOUND};
            emit(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,&ev);
        } else if (scenario == 7 && step == 1) got_ip(true); /* stale IP before association */
        else if (step == 1 && scenario != 3) association();
        else if (step == 2 && scenario == 0) got_ip(true);
        else if (step == 2 && scenario == 5) got_ip(false);
        else if (step == 2 && scenario == 6) { memset(current_ap.bssid,0x66,6); got_ip(true); }
    }
    uint32_t result=g->bits;
    if (!(result & b)) now_us += (int64_t)ticks * 1000;
    if (clear) g->bits &= ~b;
    return result;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex_stub; }
int xSemaphoreTake(SemaphoreHandle_t m,TickType_t t) { (void)t; assert(m && !mutex_stub); mutex_stub=1; return pdTRUE; }
int xSemaphoreGive(SemaphoreHandle_t m) { assert(m && mutex_stub); mutex_stub=0; return pdTRUE; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return owner_id ? (void *)&current_ap : (void *)&owner_id; }
int xTaskCreate(void (*fn)(void *),const char *n,unsigned s,void *a,unsigned p,TaskHandle_t *h)
{ (void)fn;(void)n;(void)s;(void)a;(void)p;(void)h; ++tasks; return pdPASS; }
void vTaskDelay(TickType_t t) { now_us += (int64_t)t*1000; if(run_reconnect_once) longjmp(reconnect_exit,1); }
esp_err_t esp_netif_init(void) { return ESP_OK; }
esp_err_t esp_event_loop_create_default(void) { return ESP_ERR_INVALID_STATE; }
esp_netif_t *esp_netif_create_default_wifi_sta(void) { ++netifs; return &sta_stub; }
esp_netif_t *esp_netif_create_default_wifi_ap(void) { ++netifs; return &ap_stub; }
void esp_netif_destroy_default_wifi(void *n) { assert(n==&ap_stub && !rf); --netifs; }
esp_err_t esp_wifi_init(const wifi_init_config_t *c) { (void)c; return ESP_OK; }
esp_err_t esp_wifi_set_country_code(const char *c,bool ieee) { assert(!strcmp(c,"CN") && ieee); return ESP_OK; }
esp_err_t esp_wifi_set_storage(int s) { assert(s==WIFI_STORAGE_RAM); return ESP_OK; }
esp_err_t esp_event_handler_register(esp_event_base_t b,int id,void (*fn)(void *,esp_event_base_t,int32_t,void *),void *a)
{ (void)b;(void)id;(void)a; if(fail_register) { --fail_register; return ESP_FAIL; } handler=fn; return ESP_OK; }
esp_err_t esp_event_post(esp_event_base_t b,int id,void *d,size_t n,TickType_t t)
{ (void)n;(void)t; if(fence_fail) return ESP_FAIL; emit(b,id,d); return ESP_OK; }
esp_err_t esp_wifi_stop(void)
{
    assert(random_active || random_transition || !rf);
    if(fail_stop) { --fail_stop; return ESP_FAIL; }
    rf=false;
    /* Deliver old disconnect/IP before fence; provisioning must discard them. */
    emit(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,NULL);
    emit(IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    return ESP_OK;
}
esp_err_t esp_wifi_start(void)
{
    assert(random_transition && !random_active); /* SAR off, but RF not qualified yet. */
    ps_awake=false;
    if(fail_start) { --fail_start; return ESP_FAIL; }
    rf=true;
    if(mode==WIFI_MODE_STA) emit(WIFI_EVENT,WIFI_EVENT_STA_START,NULL);
    return ESP_OK;
}
esp_err_t esp_wifi_set_ps(int p) { assert(rf && p==WIFI_PS_NONE && random_transition && !random_active); if(fail_ps) { --fail_ps; return ESP_FAIL; } ps_awake=true; return ESP_OK; }
esp_err_t esp_wifi_set_mode(int m) { assert(!rf); assert(m==WIFI_MODE_STA || m==WIFI_MODE_AP); mode=m; return ESP_OK; }
esp_err_t esp_wifi_set_config(int iface,const wifi_config_t *c)
{ assert(!rf); assert(iface==(mode==WIFI_MODE_STA ? WIFI_IF_STA : WIFI_IF_AP)); config=*c; if(fail_config) {--fail_config;return ESP_FAIL;} return ESP_OK; }
esp_err_t esp_wifi_connect(void) { assert(rf && mode==WIFI_MODE_STA); ++connects; step=0; return ESP_OK; }
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *ap) { *ap=current_ap; return ESP_OK; }
esp_err_t esp_netif_get_ip_info(esp_netif_t *n,esp_netif_ip_info_t *ip) { *ip=n->ip; return ESP_OK; }
esp_err_t esp_netif_set_ip_info(esp_netif_t *n,const esp_netif_ip_info_t *ip) { n->ip=*ip; return ESP_OK; }
esp_err_t esp_netif_dhcps_start(esp_netif_t *n) { assert(n==&ap_stub); return ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED; }
esp_err_t esp_netif_dhcps_stop(esp_netif_t *n) { assert(n==&ap_stub); return ESP_OK; }
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *c,bool block)
{ assert(mode==WIFI_MODE_STA && !block && c->show_hidden && c->scan_time.active.max<=120); scan_pending=true; ++scan_lists; return ESP_OK; }
esp_err_t esp_wifi_scan_stop(void) { scan_pending=false; return ESP_OK; }
esp_err_t esp_wifi_scan_get_ap_num(uint16_t *n) { *n=4; return ESP_OK; }
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *n,wifi_ap_record_t *r)
{
    if(fail_records) { --fail_records; return ESP_FAIL; }
    assert(*n==4); memset(r,0,*n*sizeof *r);
    memcpy(r[0].ssid,"valid",6); r[0].rssi=-40;r[0].authmode=WIFI_AUTH_WPA2_PSK;
    r[1].ssid[0]=0xff; /* invalid UTF-8 */
    memcpy(r[2].ssid,"bad\n",5);
    memset(r[3].ssid,'x',32); return ESP_OK;
}
esp_err_t esp_wifi_clear_ap_list(void) { scan_lists=0; return ESP_OK; }
esp_err_t config_store_get_str(const char *ns,const char *key,char *out,size_t *n)
{ assert(!strcmp(ns,"wifi_cfg")); if(!have_creds)return ESP_ERR_NVS_NOT_FOUND; const char *s=!strcmp(key,"ssid") ? "old-network" : "old-password"; assert(*n>strlen(s)); strcpy(out,s); *n=strlen(s)+1; return ESP_OK; }
esp_err_t event_journal_submit(int t,const char *s,size_t n,int64_t ms) { (void)t;(void)s;(void)n;(void)ms; ++journal; return ESP_OK; }
void led_status_post(int p) { (void)p; ++led; }
void runtime_random_wifi_transition_begin(void) { random_transition=true; random_active=false; }
void runtime_random_wifi_started(bool active) { assert(active ? (rf && ps_awake) : !rf); random_active=active; random_transition=false; }
int64_t esp_timer_get_time(void) { return now_us; }
const char *esp_err_to_name(esp_err_t e) { (void)e;return "error"; }

static void reconnect_once(void)
{
    run_reconnect_once=true;
    if(!setjmp(reconnect_exit)) reconnect_task(NULL);
    run_reconnect_once=false;
}

static void attempt(unsigned test,wifi_setup_failure_t expected)
{
    scenario=test;
    wifi_setup_result_t r;
    esp_err_t e=wifi_link_provision_candidate("new-network","new-password",100,&r);
    assert(r.failure==expected);
    if(expected==WIFI_SETUP_OK) { assert(e==ESP_OK && r.associated && r.dhcp && r.epoch && wifi_link_session()==r.epoch); }
    else { assert(e!=ESP_OK && !wifi_link_session() && !wifi_link_radio_active()); }
}
int main(void)
{
    assert(wifi_link_start()==ESP_ERR_NVS_NOT_FOUND && !rf);
    fail_register=1;
    assert(wifi_link_provision_prepare()==ESP_FAIL);
    atomic_store(&http_ready,true);
    assert(wifi_link_provision_prepare()==ESP_OK);
    assert(owned() && previous_http_ready && !atomic_load(&http_ready));
    assert(wifi_link_provision_prepare()==ESP_OK && previous_http_ready);
    assert(netifs==1 && connects==0);
    xEventGroupSetBits(events,retry); /* A retry consumed before prepare cannot bypass its gate. */
    reconnect_once();
    assert(connects==0 && !mutex_stub);
    wifi_setup_network_t out[4]; size_t count;
    owner_id=1;
    assert(wifi_link_provision_prepare()==ESP_ERR_INVALID_STATE);
    assert(wifi_link_provision_ap_stop()==ESP_ERR_INVALID_STATE);
    owner_id=0;
    assert(wifi_link_provision_scan(out,65,&count)==ESP_ERR_INVALID_ARG);
    assert(wifi_link_provision_scan(out,4,&count)==ESP_OK && count==2);
    assert(!strcmp(out[0].ssid,"valid") && strlen(out[1].ssid)==32);
    assert(!scan_lists && !rf && !random_active);
    scan_timeout=true;
    assert(wifi_link_provision_scan(out,4,&count)==ESP_ERR_TIMEOUT && !scan_lists && !rf);
    scan_timeout=false; fail_records=1;
    assert(wifi_link_provision_scan(out,4,&count)==ESP_FAIL && !scan_lists && !rf);
    assert(wifi_link_provision_scan(NULL,0,&count)==ESP_OK && !count && !scan_lists);
    for(int i=0;i<20;++i) {
        assert(wifi_link_provision_ap_start("ADH-Setup-A1B2C3","0123456789abcdef")==ESP_OK);
        assert(config.ap.authmode==WIFI_AUTH_WPA2_PSK && config.ap.pairwise_cipher==WIFI_CIPHER_TYPE_CCMP);
        assert(ntohl(ap_stub.ip.ip.addr)==0xc0a80401 && ntohl(ap_stub.ip.netmask.addr)==0xffffff00);
        wifi_setup_result_t r;
        assert(wifi_link_provision_candidate("x","12345678",100,&r)==ESP_ERR_INVALID_STATE);
        assert(wifi_link_provision_ap_stop()==ESP_OK && !wifi_link_session());
    }
    assert(netifs==2 && !tasks);
    assert(wifi_link_provision_ap_start("ADH-Setup-A1B2C3","weak")==ESP_ERR_INVALID_ARG);
    attempt(1,WIFI_SETUP_AUTH_FAILED); attempt(2,WIFI_SETUP_NO_AP);
    attempt(3,WIFI_SETUP_ASSOC_TIMEOUT); attempt(4,WIFI_SETUP_DHCP_TIMEOUT);
    attempt(5,WIFI_SETUP_DHCP_TIMEOUT); attempt(6,WIFI_SETUP_DHCP_TIMEOUT);
    attempt(7,WIFI_SETUP_ASSOC_TIMEOUT);
    attempt(0,WIFI_SETUP_OK);
    uint32_t old=wifi_link_session();
    assert(wifi_link_provision_ap_start("ADH-Setup-A1B2C3","0123456789abcdef")==ESP_OK && !wifi_link_session());
    assert(wifi_link_provision_ap_stop()==ESP_OK);
    attempt(0,WIFI_SETUP_OK); assert(wifi_link_session()!=old);
    emit(IP_EVENT,IP_EVENT_STA_LOST_IP,NULL);
    assert(!wifi_link_session());
    got_ip(true); /* A delayed IP cannot resurrect an invalidated candidate epoch. */
    assert(!wifi_link_session());
    assert(wifi_link_provision_restore(false)==ESP_OK && !rf && !random_active && !tasks);
    assert(journal==0 && led==0 && connects==9);
    assert(wifi_link_provision_prepare()==ESP_OK);
    fail_config=1;
    attempt(0,WIFI_SETUP_DRIVER_ERROR);
    fail_start=1;
    attempt(0,WIFI_SETUP_DRIVER_ERROR);
    fail_ps=1;
    wifi_setup_result_t r;
    assert(wifi_link_provision_candidate("x","12345678",100,&r)!=ESP_OK && !rf);
    assert(wifi_link_provision_ap_start("ADH-Setup-A1B2C3","0123456789abcdef")==ESP_OK);
    fail_stop=1;
    assert(wifi_link_provision_ap_stop()==ESP_FAIL && wifi_link_radio_active() && random_active && rf);
    assert(wifi_link_provision_ap_stop()==ESP_OK && !random_active);
    fence_fail=true;
    assert(wifi_link_provision_candidate("x","12345678",100,&r)==ESP_FAIL && !rf);
    fence_fail=false;
    have_creds=true;
    fail_config=1;
    assert(wifi_link_provision_restore(true)==ESP_FAIL && owned());
    owner_id=1;
    assert(wifi_link_provision_restore(true)==ESP_ERR_INVALID_STATE);
    owner_id=0;
    assert(wifi_link_provision_restore(true)==ESP_OK && rf && tasks==1);
    assert(!setup_owner && !owned() && atomic_load(&http_ready));
    assert(!strcmp((char *)config.sta.ssid,"old-network") && !strcmp((char *)config.sta.password,"old-password"));
    assert(xEventGroupGetBits(events)&retry);
    int before=connects;
    reconnect_once(); assert(connects==before+1 && !mutex_stub);
    assert(journal==0 && led==0);
    association(); got_ip(true); /* Normal path keeps its original journal/LED behavior. */
    assert(wifi_link_session() && journal==1 && led==1);
#if CONFIG_CAB_ERP_GATEWAY
    const network_transport_t routes[] = {NETWORK_ETHERNET, NETWORK_CELLULAR, NETWORK_WIFI, NETWORK_NONE};
    for (unsigned i=0;i<4;++i) {
        active_route=routes[i];unsigned prior=network_invalidations;
        wifi_event_sta_disconnected_t lost={.reason=WIFI_REASON_NO_AP_FOUND};
        emit(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,&lost);
        got_ip(true);emit(IP_EVENT,IP_EVENT_STA_LOST_IP,NULL);
        assert(network_invalidations==prior+(i<2?0:3));
    }
    puts("PASS real WiFi callbacks: unused WiFi disconnect/IP replace/lost-IP preserve active Ethernet/Cellular generation");
#endif
    assert(wifi_link_provision_prepare()==ESP_OK && !wifi_link_session());
    assert(wifi_link_provision_restore(false)==ESP_OK && !rf);
    before=connects;
    xEventGroupSetBits(events,retry); reconnect_once();
    assert(connects==before); /* Even an old pending retry cannot restart no-credential radio. */
    assert(netifs==1 && tasks==1 && !scan_lists && !mutex_stub);
    fail_ps=1;
    assert(wifi_link_start()==ESP_FAIL && wifi_link_radio_active() && rf && !random_active && random_transition);
    assert(wifi_link_provision_prepare()==ESP_OK);
    assert(wifi_link_provision_restore(false)==ESP_OK);
    fail_start=1; fail_stop=1;
    assert(wifi_link_start()==ESP_FAIL && wifi_link_radio_active() && !random_active && random_transition);
    assert(wifi_link_provision_prepare()==ESP_OK);
    assert(wifi_link_provision_restore(false)==ESP_OK && !random_active);
    puts("provision WiFi: event/epoch, AP isolation, scan UTF-8/bounds, entropy/fault/resource tests passed");
    return 0;
}
