/* Real Manager + Session + gateway + real WiFi event publisher. No fake epoch. */
#define WIFI_LINK_REAL_TEST 1
#define main original_network_main
#define wifi_link_session unused_fake_wifi_session
#define wifi_link_rssi unused_fake_wifi_rssi
#define available base_available
#define event_journal_submit base_event_journal_submit
#include "test_network_session.c"
#undef main
#undef wifi_link_session
#undef wifi_link_rssi
#undef available
#undef event_journal_submit
#include "wifi_link.h"
#include "erp_https.h"
#include "ethernet_link.h"
#include "runtime_events.h"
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
static int native_sta, native_eth, native_previous;
static esp_netif_t *restored_pointer;
static uint32_t eth_epoch, candidate_epoch, audit_epoch;
static unsigned eth_hello, eth_report, eth_audits;
enum promotion_schedule { NO_ETH_EVENT, EVENT_FIRST, EVENT_AT_CAS, EVENT_BEFORE_ADOPTION,
                          DROP_ETHERNET, FAIL_ETHERNET_SETTER, INVALIDATE_GENERATION,
                          DROP_ETHERNET_BEFORE_ADOPTION };
static enum promotion_schedule eth_schedule;
static bool cas_armed, event_contended;
static esp_netif_t *native_pointer=(esp_netif_t *)&native_eth;
void test_wifi_event(unsigned kind);
void test_wifi_init(void);
bool test_start_wifi_event(unsigned kind);
void test_join_wifi_event(void);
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
esp_netif_t *esp_netif_get_default_netif(void)
{
    test_assert_unlocked();
    return native_pointer;
}
esp_err_t esp_netif_set_default_netif(esp_netif_t *p)
{
    test_assert_unlocked();
    assert(p);
    if (p != (esp_netif_t *)&native_sta) {
        restored_pointer = p;
        ++restores;
        if (restore_fail) return ESP_FAIL;
    }
    native_pointer=p;return ESP_OK;
}
esp_err_t wifi_link_make_default(void); /* actual WiFi implementation */
void *test_sta_pointer(void) { return &native_sta; }
uint32_t ethernet_link_session(void) { return eth_epoch; }
uint32_t ethernet_link_session_locked(void) { return eth_epoch; }
void ethernet_link_session_lock(void) {}
void ethernet_link_session_unlock(void) {}

esp_err_t ethernet_link_make_default(void)
{
    test_assert_unlocked();
    assert(eth_epoch);
    if (eth_schedule == FAIL_ETHERNET_SETTER) return ESP_FAIL;
    native_pointer = (esp_netif_t *)&native_eth;
    if (eth_schedule == EVENT_FIRST) {
        assert(!test_start_wifi_event(event_kind));
        test_join_wifi_event();
    }
    if (eth_schedule == DROP_ETHERNET) eth_epoch = 0;
    if (eth_schedule == INVALIDATE_GENERATION) network_manager_invalidate();
    cas_armed = eth_schedule == EVENT_AT_CAS;
    return ESP_OK;
}

void test_manager_cas_committed(void)
{
    if (!cas_armed) return;
    cas_armed = false;
    event_contended = test_start_wifi_event(event_kind);
}

esp_err_t event_journal_submit(uint16_t type, const void *body, size_t size, uint64_t time)
{
    test_assert_unlocked();
    if (type != RUNTIME_EVENT_NETWORK) return base_event_journal_submit(type, body, size, time);
    cJSON *event = cJSON_ParseWithLength(body, size);
    assert(event);
    if (cJSON_GetObjectItemCaseSensitive(event, "candidate")->valueint == NETWORK_ETHERNET) {
        ++eth_audits;
        audit_epoch = (uint32_t)cJSON_GetObjectItemCaseSensitive(event, "generation")->valuedouble;
        if (eth_schedule == EVENT_AT_CAS) test_join_wifi_event();
        if (eth_schedule == EVENT_BEFORE_ADOPTION) {
            assert(!test_start_wifi_event(event_kind));
            test_join_wifi_event();
        }
        if (eth_schedule == DROP_ETHERNET_BEFORE_ADOPTION) eth_epoch = 0;
        if (eth_schedule == EVENT_AT_CAS || eth_schedule == EVENT_BEFORE_ADOPTION ||
            eth_schedule == DROP_ETHERNET_BEFORE_ADOPTION) {
            assert(network_manager_transport() == NETWORK_ETHERNET);
            assert(network_manager_state() == NETWORK_ETHERNET_ONLINE);
            assert(server_session_generation() == candidate_epoch - 1);
            assert(!server_session_ready() && !network_manager_server_online());
            assert(!server_session_command_allowed(candidate_epoch));
        }
    }
    cJSON_Delete(event);
    return ESP_OK;
}
esp_err_t https_post_wifi(const char *u,const char *j,const char *a,char *r,size_t n,int *s) {return https_post(u,j,a,r,n,s);}
esp_err_t https_post_ethernet(const char *url, const char *json, const char *auth,
                              char *response, size_t capacity, int *status)
{
    test_assert_unlocked();
    assert(strstr(url, "/session/bootstrap") || strstr(url, "/session/ready"));
    bool hello = strstr(url, "/session/bootstrap") != NULL;
    if (hello) ++eth_hello;
    else ++eth_report;
    esp_err_t result = https_post(url, json, auth, response, capacity, status);
    assert(result == ESP_OK && *status == 200);
    cJSON *ack = cJSON_Parse(response);
    assert(ack);
    uint32_t generation = (uint32_t)cJSON_GetObjectItemCaseSensitive(ack, "generation")->valuedouble;
    if (hello) candidate_epoch = generation;
    else assert(candidate_epoch == generation);
    assert(cJSON_ReplaceItemInObjectCaseSensitive(ack, "sessionId", cJSON_CreateString("ethernet-session")));
    assert(cJSON_PrintPreallocated(ack, response, (int)capacity, false));
    cJSON_Delete(ack);
    return result;
}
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
static uint32_t ready_wifi(erp_gateway_command_t *command)
{
    eth_schedule = NO_ETH_EVENT;
    eth_epoch = 0;
    cell_up = false;
    restore_fail = false;
    restored_pointer = NULL;
    test_wifi_event(3);
    network_manager_refresh();
    assert(server_session_init() == ESP_OK);
    handshake();
    assert(network_manager_transport() == NETWORK_WIFI && network_manager_server_online());
    bool present;
    assert(erp_gateway_poll(command, &present) == ESP_OK && present && authorized(command));
    /* Native default ownership can differ from the logical route. */
    native_pointer = (esp_netif_t *)&native_previous;
    return network_manager_generation();
}

static void ethernet_promotion(enum promotion_schedule mode, unsigned kind, bool fail_restore)
{
    erp_gateway_command_t old_command;
    uint32_t base = ready_wifi(&old_command);
    uint32_t wifi_before = wifi_link_session();
    uint32_t link = eth_epoch = 42;
    unsigned hello = eth_hello, report = eth_report, audits = eth_audits;
    unsigned prior_restores = restores, errors = restore_errors;
    event_kind = kind;
    eth_schedule = mode;
    restore_fail = fail_restore;
    event_contended = false;
    esp_err_t result = server_session_tick(false, false, false);
    assert(eth_hello == hello + 1 && eth_report == report + 1 && candidate_epoch == base + 1);

    if (mode == EVENT_AT_CAS || mode == EVENT_BEFORE_ADOPTION) {
        fprintf(stderr, "promotion at %s: contention=%d candidate=%lu manager=%lu audit=%lu ready=%d online=%d\n",
                mode == EVENT_AT_CAS ? "CAS" : "journal", event_contended,
                (unsigned long)candidate_epoch, (unsigned long)network_manager_generation(),
                (unsigned long)audit_epoch, server_session_ready(), network_manager_server_online());
        assert(network_manager_generation() == candidate_epoch);
        assert(mode != EVENT_AT_CAS || event_contended);
        assert(result == ESP_OK && network_manager_transport() == NETWORK_ETHERNET);
        assert(network_manager_state() == NETWORK_SERVER_READY);
        assert(eth_epoch == link && wifi_link_session() != wifi_before);
        assert(eth_audits == audits + 1 && audit_epoch == candidate_epoch);
        assert(server_session_generation() == candidate_epoch && !strcmp(server_session_id(), "ethernet-session"));
        assert(server_session_ready() && network_manager_server_online() && !authorized(&old_command));
        assert(native_pointer == (esp_netif_t *)&native_eth && restores == prior_restores);
        erp_gateway_command_t new_command;
        bool present;
        assert(erp_gateway_poll(&new_command, &present) == ESP_OK && present && authorized(&new_command));
        assert(new_command.generation == candidate_epoch);
        assert(server_session_tick(false, false, false) == ESP_OK);
        assert(eth_hello == hello + 1 && eth_report == report + 1);
        eth_epoch = 0;
        assert(!network_manager_is_current(candidate_epoch));
        assert(!server_session_ready() && !network_manager_server_online() && !authorized(&new_command));
    } else if (mode == DROP_ETHERNET_BEFORE_ADOPTION) {
        assert(result == ESP_ERR_INVALID_STATE && network_manager_transport() == NETWORK_ETHERNET);
        assert(eth_audits == audits + 1 && audit_epoch == candidate_epoch);
        assert(eth_epoch == 0 && network_manager_generation() == candidate_epoch);
        assert(server_session_generation() == base && !server_session_ready());
        assert(!network_manager_server_online() && !server_session_command_allowed(candidate_epoch));
        assert(!authorized(&old_command) && restores == prior_restores);
        puts("PASS Ethernet link lost after commit, before adoption; no candidate authorization");
    } else {
        assert(eth_audits == audits && network_manager_transport() != NETWORK_ETHERNET);
        assert(server_session_generation() == base && !strcmp(server_session_id(), "server-session"));
        assert(!server_session_command_allowed(candidate_epoch));
        assert(eth_epoch == (mode == DROP_ETHERNET ? 0 : link));
        if (mode == EVENT_FIRST || mode == INVALIDATE_GENERATION) {
            if (mode == EVENT_FIRST) assert(wifi_link_session() != wifi_before);
            else assert(wifi_link_session() == wifi_before);
            assert(network_manager_generation() > base);
            assert(!server_session_ready() && !network_manager_server_online() && !authorized(&old_command));
        } else {
            assert(result == ESP_OK && network_manager_generation() == base);
            assert(network_manager_transport() == NETWORK_WIFI && wifi_link_session() == wifi_before);
            assert(server_session_ready() && network_manager_server_online() && authorized(&old_command));
        }
        assert(restores == prior_restores + (mode != FAIL_ETHERNET_SETTER));
        assert(restore_errors == errors + fail_restore);
        if (mode != FAIL_ETHERNET_SETTER) assert(restored_pointer == (esp_netif_t *)&native_previous);
        /* Address replacement can select STA again on the following worker refresh. */
        if (mode != EVENT_FIRST || kind != 2)
            assert(native_pointer == (esp_netif_t *)(fail_restore ? &native_eth : &native_previous));
        printf("PASS rejected Ethernet promotion mode=%d event=%u rollback_failure=%d\n",
               mode, kind, fail_restore);
    }
}

int main(int argc,char **argv)
{
    test_wifi_init();assert(erp_gateway_init()==ESP_OK);
    if (argc > 1 && !strcmp(argv[1], "ethernet-race")) {
        ethernet_promotion(EVENT_AT_CAS, 0, false);
        return 0;
    }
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
    if (argc == 1) {
        for (unsigned kind = 0; kind < 3; ++kind) {
            ethernet_promotion(EVENT_FIRST, kind, false);
            ethernet_promotion(EVENT_AT_CAS, kind, false);
        }
        ethernet_promotion(EVENT_BEFORE_ADOPTION, 0, false);
        ethernet_promotion(DROP_ETHERNET, 0, false);
        ethernet_promotion(FAIL_ETHERNET_SETTER, 0, false);
        ethernet_promotion(INVALIDATE_GENERATION, 0, false);
        ethernet_promotion(DROP_ETHERNET_BEFORE_ADOPTION, 0, false);
        ethernet_promotion(EVENT_FIRST, 0, true);
    }
    return 0;
}
