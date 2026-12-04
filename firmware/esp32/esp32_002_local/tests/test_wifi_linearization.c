/* Real Manager + Session + gateway + real WiFi event publisher. No fake epoch. */
#define WIFI_LINK_REAL_TEST 1
#define main original_network_main
#define wifi_link_session unused_fake_wifi_session
#define wifi_link_rssi unused_fake_wifi_rssi
#define available base_available
#include "test_network_session.c"
#undef main
#undef wifi_link_session
#undef wifi_link_rssi
#undef available
#include "wifi_link.h"
#include "erp_https.h"
static unsigned schedule, callback_count, event_kind, restores;
static bool restore_fail;
static unsigned restore_errors;
void test_assert_unlocked(void);
#include <stdarg.h>
void test_log_warning(const char *tag,const char *format,...)
{
    (void)tag;test_assert_unlocked();
    if (!strcmp(format,"default restore failed: %d")) {
        va_list ap;va_start(ap,format);assert(va_arg(ap,int)==ESP_FAIL);va_end(ap);++restore_errors;
    }
}
static int native_sta, native_eth;
static esp_netif_t *native_pointer=(esp_netif_t *)&native_eth;
void test_wifi_event(unsigned kind);
void test_wifi_init(void);
void test_assert_unlocked(void);
static bool available(void)
{
    test_assert_unlocked();
    ++callback_count;
    /* Old implementation checks candidate WiFi, then calls this external
     * callback during its final is_current(base): exact check-to-CAS gap. */
    if (schedule && native_pointer==(esp_netif_t *)&native_sta) {
        schedule=0;test_wifi_event(event_kind);
    }
    return base_available();
}
esp_netif_t *esp_netif_get_default_netif(void) { return native_pointer; }
esp_err_t esp_netif_set_default_netif(esp_netif_t *p)
{
    test_assert_unlocked();assert(p); if(p==(esp_netif_t *)&native_eth) {++restores;if(restore_fail)return ESP_FAIL;}
    native_pointer=p;return ESP_OK;
}
esp_err_t wifi_link_make_default(void); /* actual WiFi implementation */
void *test_sta_pointer(void) { return &native_sta; }
uint32_t ethernet_link_session(void) { return 0; }
esp_err_t ethernet_link_make_default(void) { assert(0);return ESP_FAIL; }
esp_err_t https_post_wifi(const char *u,const char *j,const char *a,char *r,size_t n,int *s) {return https_post(u,j,a,r,n,s);}
esp_err_t https_post_ethernet(const char *u,const char *j,const char *a,char *r,size_t n,int *s) {(void)u;(void)j;(void)a;(void)r;(void)n;(void)s;return ESP_FAIL;}
esp_err_t https_post_diagnosed(const char *u,const char *j,const char *a,char *r,size_t n,int *s,https_diagnostics_t *d) {(void)d;return https_post(u,j,a,r,n,s);}
static void ready_cell(void)
{
    schedule=0;restore_fail=false;native_pointer=(esp_netif_t *)&native_eth;
    test_wifi_event(0); /* real LOST_IP */
    cell_up=true;protocol=1;lease_ms=120000;
    network_manager_set_cell_transport(cell_post,available);network_manager_refresh();
    assert(server_session_init()==ESP_OK);handshake();
    assert(network_manager_transport()==NETWORK_CELLULAR && network_manager_server_online());
    test_wifi_event(3); /* real GOT_IP */
}
int main(int argc,char **argv)
{
    test_wifi_init();assert(erp_gateway_init()==ESP_OK);
    unsigned first=argc>1?(unsigned)strtoul(argv[1],NULL,10):0;
    unsigned last=argc>1?first+1:3;
    for(unsigned kind=first;kind<last;++kind) {
        ready_cell();erp_gateway_command_t command;bool present;
        assert(erp_gateway_poll(&command,&present)==ESP_OK && present && authorized(&command));
        uint32_t g=network_manager_generation(),w=wifi_link_session();
        char id[65];strcpy(id,server_session_id());unsigned before=restores;
        event_kind=kind;schedule=1;
        assert(!network_manager_confirm_wifi_recovery(g,w));
        assert(!schedule && restores==before+1 && native_pointer==(esp_netif_t *)&native_eth);
        assert(network_manager_transport()==NETWORK_CELLULAR && network_manager_generation()==g);
        assert(network_manager_server_online() && server_session_generation()==g && !strcmp(id,server_session_id()));
        assert(authorized(&command));
        puts("PASS event-first real WiFi handler rejects promotion, preserves Cell generation/session/id/auth/command and restores actual native pointer");
        ready_cell();g=network_manager_generation();w=wifi_link_session();
        assert(network_manager_confirm_wifi_recovery(g,w));
        assert(network_manager_transport()==NETWORK_WIFI && network_manager_generation()==g+1);
        assert(!network_manager_server_online() && native_pointer==(esp_netif_t *)&native_sta);
        assert(server_session_generation()==g && !strcmp(server_session_id(),"server-session"));
        handshake();assert(network_manager_server_online() && server_session_generation()==g+1);
        assert(!strcmp(server_session_id(),"server-session") && !authorized(&command));
        erp_gateway_command_t new_command;
        assert(erp_gateway_poll(&new_command,&present)==ESP_OK && present && authorized(&new_command));
        test_wifi_event(kind);
        assert(network_manager_transport()==NETWORK_WIFI && network_manager_generation()==g+2);
        assert(!network_manager_server_online() && !network_manager_is_current(g+1) && !authorized(&command));
        assert(server_session_generation()==g+1 && !strcmp(server_session_id(),"server-session"));
        assert(!authorized(&new_command) && !server_session_command_allowed(g+1));
        assert(native_pointer==(esp_netif_t *)&native_sta);
        puts("PASS commit-first real WiFi handler revokes new WiFi generation/auth; old command never revived");
    }
    ready_cell();uint32_t g=network_manager_generation(),w=wifi_link_session();
    event_kind=0;schedule=1;restore_fail=true;
    assert(!network_manager_confirm_wifi_recovery(g,w));
    assert(native_pointer==(esp_netif_t *)&native_sta && network_manager_generation()==g);
    assert(network_manager_transport()==NETWORK_CELLULAR && network_manager_server_online() && server_session_command_allowed(g));
    assert(!network_manager_is_current(g+1) && restore_errors==1);
    puts("PASS native restore failure truthfully leaves STA pointer; rejected WiFi has no auth, independent valid UART Cell lease survives");
    return 0;
}
