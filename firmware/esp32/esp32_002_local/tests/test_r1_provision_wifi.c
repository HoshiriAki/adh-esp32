/* ESP-IDF boundary fake exercising actual R1 provisioning-mode callbacks. */
#include "test_provision_wifi_stubs.h"
#define WIFI_MODE_APSTA 3
#define ESP_ERR_WIFI_NOT_CONNECT 9
esp_err_t esp_wifi_disconnect(void);
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t *,char *);
esp_err_t esp_netif_set_default_netif(esp_netif_t *);
#include "wifi_link.c"

esp_event_base_t WIFI_EVENT="WiFi",IP_EVENT="IP";
static int mode,started,stopped,power_updates,connects,disconnects,manager_updates;
static bool rf,upstream,wait_connect,skip_disconnect_event,did_ap_cfg;
static int scenario,step;
static int64_t now;
static esp_netif_t sta_mock,ap_mock;
static wifi_ap_record_t upstream_ap;
static uint8_t ap_ssid[32];
static struct { uint32_t bits; } group;
static void (*handler)(void *,esp_event_base_t,int32_t,void *);
static void emit(esp_event_base_t b,int id,void *p){assert(handler);handler(NULL,b,id,p);}
static void disconnect_event(unsigned reason){wifi_event_sta_disconnected_t d={.reason=reason};upstream=false;emit(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,&d);}
static void got_ip(void){ip_event_got_ip_t ev={.esp_netif=&sta_mock};IP4_ADDR(&ev.ip_info.ip,10,0,0,55);IP4_ADDR(&ev.ip_info.netmask,255,255,255,0);sta_mock.ip=ev.ip_info;emit(IP_EVENT,IP_EVENT_STA_GOT_IP,&ev);}
static void associated(void){wifi_event_sta_connected_t e={.ssid_len=(uint8_t)strlen(candidate_ssid)};memcpy(e.ssid,candidate_ssid,e.ssid_len);memset(e.bssid,0xbe,6);memcpy(upstream_ap.bssid,e.bssid,6);upstream=true;emit(WIFI_EVENT,WIFI_EVENT_STA_CONNECTED,&e);}
void network_manager_wifi_changed_locked(void){manager_updates++;}
void led_status_post(int v){(void)v;abort();}
esp_err_t event_journal_submit(int t,const char *x,size_t n,int64_t ms){(void)t;(void)x;(void)n;(void)ms;abort();}
int64_t esp_timer_get_time(void){return now;}
EventGroupHandle_t xEventGroupCreate(void){return (EventGroupHandle_t)&group;}
EventBits_t xEventGroupGetBits(EventGroupHandle_t g){return g->bits;}
EventBits_t xEventGroupClearBits(EventGroupHandle_t g,EventBits_t b){unsigned old=g->bits;g->bits&=~b;return old;}
EventBits_t xEventGroupSetBits(EventGroupHandle_t g,EventBits_t b){return g->bits|=b;}
EventBits_t xEventGroupWaitBits(EventGroupHandle_t g,EventBits_t b,int clear,int all,TickType_t ticks){(void)all;
    if(!(g->bits&b)&&b==setup_changed&&candidate_live&&wait_connect){
        ++step;
        if(scenario==1){wait_connect=false;disconnect_event(WIFI_REASON_AUTH_FAIL);}
        else if(step==1){got_ip();assert(!wifi_link_session());associated();}
        else if(step==2){wait_connect=false;got_ip();}
    }
    if(!(g->bits&b))now+=(int64_t)ticks*1000;
    unsigned result=g->bits;if(clear)g->bits&=~b;return result;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void){return &group;}
int xSemaphoreTake(SemaphoreHandle_t s,TickType_t n){(void)n;assert(s);return pdTRUE;}
int xSemaphoreGive(SemaphoreHandle_t s){assert(s);return pdTRUE;}
TaskHandle_t xTaskGetCurrentTaskHandle(void){return &group;}
int xTaskCreate(void (*fn)(void *),const char *n,unsigned s,void *a,unsigned p,TaskHandle_t *h){(void)fn;(void)n;(void)s;(void)a;(void)p;(void)h;abort();}
void vTaskDelay(TickType_t t){(void)t;abort();}
esp_err_t esp_netif_init(void){return ESP_OK;}
esp_err_t esp_event_loop_create_default(void){return ESP_OK;}
esp_netif_t *esp_netif_create_default_wifi_sta(void){return &sta_mock;}
esp_netif_t *esp_netif_create_default_wifi_ap(void){return &ap_mock;}
void esp_netif_destroy_default_wifi(void *netif){assert(!rf&&netif==&ap_mock);}
esp_err_t esp_wifi_init(const wifi_init_config_t *c){(void)c;return ESP_OK;}
esp_err_t esp_wifi_set_country_code(const char *c,bool d){assert(!strcmp(c,"CN")&&d);return ESP_OK;}
esp_err_t esp_wifi_set_storage(int s){assert(s==WIFI_STORAGE_RAM);return ESP_OK;}
esp_err_t esp_event_handler_register(esp_event_base_t b,int id,void (*fn)(void *,esp_event_base_t,int32_t,void *),void *a){(void)b;(void)id;(void)a;handler=fn;return ESP_OK;}
esp_err_t esp_event_post(esp_event_base_t b,int id,void *d,size_t n,TickType_t t){(void)n;(void)t;emit(b,id,d);return ESP_OK;}
void runtime_random_wifi_transition_begin(void){assert(!rf);}
void runtime_random_wifi_started(bool active){assert(active==rf);power_updates++;}
esp_err_t esp_wifi_set_mode(int m){assert(!rf);mode=m;return ESP_OK;}
esp_err_t esp_wifi_start(void){assert(!rf);rf=true;started++;return ESP_OK;}
esp_err_t esp_wifi_stop(void){assert(rf);rf=false;stopped++;return ESP_OK;}
esp_err_t esp_wifi_set_ps(int ps){assert(rf&&ps==WIFI_PS_NONE);return ESP_OK;}
esp_err_t esp_wifi_set_config(int iface,const wifi_config_t *cfg){assert(mode==WIFI_MODE_APSTA);if(iface==WIFI_IF_AP){assert(!rf&&!did_ap_cfg);did_ap_cfg=true;memcpy(ap_ssid,cfg->ap.ssid,sizeof ap_ssid);}else{assert(iface==WIFI_IF_STA&&rf&&did_ap_cfg&&!upstream&&!strcmp((char *)cfg->sta.ssid,"upstream"));}return ESP_OK;}
esp_err_t esp_wifi_connect(void){assert(rf&&mode==WIFI_MODE_APSTA&&!upstream);connects++;wait_connect=true;step=0;return ESP_OK;}
esp_err_t esp_wifi_disconnect(void){assert(rf&&ap_running&&mode==WIFI_MODE_APSTA&&upstream);disconnects++;if(!skip_disconnect_event)disconnect_event(0);return ESP_OK;}
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t *out){if(!upstream)return ESP_ERR_WIFI_NOT_CONNECT;*out=upstream_ap;return ESP_OK;}
esp_err_t esp_netif_get_ip_info(esp_netif_t *netif,esp_netif_ip_info_t *out){*out=netif->ip;return ESP_OK;}
esp_err_t esp_netif_set_ip_info(esp_netif_t *netif,const esp_netif_ip_info_t *in){netif->ip=*in;return ESP_OK;}
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t *netif,char *out){strcpy(out,netif==&sta_mock?"st1":"ap2");return ESP_OK;}
esp_err_t esp_netif_set_default_netif(esp_netif_t *n){(void)n;abort();}
esp_err_t esp_netif_dhcps_start(esp_netif_t *n){assert(n==&ap_mock&&rf);return ESP_OK;}
esp_err_t esp_netif_dhcps_stop(esp_netif_t *n){assert(n==&ap_mock&&!rf);return ESP_OK;}
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t *cfg,bool block){assert(rf&&!block&&cfg->show_hidden);emit(WIFI_EVENT,WIFI_EVENT_SCAN_DONE,NULL);return ESP_OK;}
esp_err_t esp_wifi_scan_stop(void){abort();}
esp_err_t esp_wifi_scan_get_ap_num(uint16_t *n){*n=0;return ESP_OK;}
esp_err_t esp_wifi_scan_get_ap_records(uint16_t *n,wifi_ap_record_t *r){(void)n;(void)r;abort();}
esp_err_t esp_wifi_clear_ap_list(void){return ESP_OK;}
esp_err_t config_store_get_str(const char *n,const char *k,char *out,size_t *size){(void)n;(void)k;(void)out;(void)size;return ESP_ERR_NVS_NOT_FOUND;}
const char *esp_err_to_name(esp_err_t e){(void)e;return "error";}
static esp_err_t attempt(wifi_setup_result_t *out){return wifi_link_provision_candidate("upstream","not-a-real-key",50,out);}
int main(void){
    assert(wifi_link_provision_prepare()==ESP_OK);
    assert(wifi_link_provision_ap_start("ADH-Setup-A1B2C3","0123456789abcdef")==ESP_OK);
    char iface[16];assert(wifi_link_provision_ap_ifname(iface,sizeof iface)==ESP_OK&&!strcmp(iface,"ap2"));
    assert(started==1&&!stopped&&power_updates==1&&ntohl(ap_mock.ip.ip.addr)==0xc0a80401);
    int before=manager_updates;
    wifi_setup_result_t r={0};
    scenario=1;assert(attempt(&r)!=ESP_OK&&r.failure==WIFI_SETUP_AUTH_FAILED&&!wifi_link_session());
    assert(ap_running&&rf&&manager_updates==before);
    uint32_t last=r.epoch;
    scenario=0;assert(attempt(&r)==ESP_OK&&r.epoch>last&&wifi_link_session()==r.epoch);
    wifi_link_session_lock();assert(!wifi_link_session_locked());wifi_link_session_unlock();
    skip_disconnect_event=true;assert(wifi_link_provision_candidate_end()==ESP_ERR_TIMEOUT&&!wifi_link_session());
    assert(attempt(&r)==ESP_ERR_TIMEOUT&&connects==2); /* no new epoch on unconfirmed stop */
    disconnect_event(0);got_ip();assert(!wifi_link_session());
    skip_disconnect_event=false;assert(attempt(&r)==ESP_OK&&r.epoch>last);
    assert(wifi_link_provision_candidate_end()==ESP_OK);
    size_t n=1;assert(wifi_link_provision_scan(NULL,0,&n)==ESP_OK&&!n);
    assert(rf&&ap_running&&started==1&&!stopped&&power_updates==1&&manager_updates==before);
    assert(!strcmp((char *)ap_ssid,"ADH-Setup-A1B2C3"));
    assert(wifi_link_provision_ap_stop()==ESP_OK&&stopped==1&&!rf);
    puts("PASS R1 Wi-Fi: same APSTA radio/AP binding through faults, retries and rescan; manager isolation and monotonic candidate epochs");
    return 0;
}
