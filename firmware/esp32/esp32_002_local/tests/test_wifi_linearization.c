/* Real Manager + Session + gateway + real WiFi event publisher. No fake epoch. */
#define WIFI_LINK_REAL_TEST 1
#define main original_network_main
#define wifi_link_session unused_fake_wifi_session
#define wifi_link_rssi unused_fake_wifi_rssi
#define event_journal_submit base_event_journal_submit
#include "test_network_session.c"
#undef main
#undef wifi_link_session
#undef wifi_link_rssi
#undef event_journal_submit
#include "wifi_link.h"
#include "erp_https.h"
#include "ethernet_link.h"
#include "runtime_events.h"
static unsigned schedule, event_kind, restores;
static bool restore_fail;
static unsigned restore_errors, ready_audits;
static bool lose_before_ready_result;
void test_assert_unlocked(void);
#include <stdarg.h>
void test_log_warning(const char *tag,const char *format,...)
{
    (void)tag;test_assert_unlocked();
    if (!strncmp(format,"default restore failed: %d", strlen("default restore failed: %d"))) {
        va_list ap;va_start(ap,format);
        int error = va_arg(ap,int);
        assert(error == ESP_FAIL || error == ESP_ERR_INVALID_STATE);
        va_end(ap);++restore_errors;
    }
}
static int native_sta, native_eth, native_previous;
static esp_netif_t *restored_pointer;
static uint32_t eth_epoch, candidate_epoch, audit_epoch;
static unsigned eth_hello, eth_report, eth_audits;
enum promotion_schedule { NO_ETH_EVENT, EVENT_FIRST, EVENT_AT_CAS, EVENT_BEFORE_ADOPTION,
                          DROP_ETHERNET, FAIL_ETHERNET_SETTER, INVALIDATE_GENERATION,
                          DROP_ETHERNET_BEFORE_ADOPTION, CELL_LOSS_BEFORE_COMMIT,
                          CELL_ABA_BEFORE_COMMIT, CELL_LOSS_AT_CAS };
static enum promotion_schedule eth_schedule;
static bool cas_armed, event_contended;
static unsigned loss_before_lock, sta_cell_event;
uint64_t test_cell_revision(void);
uint32_t test_authenticated_epoch(void);
static esp_netif_t *native_pointer=(esp_netif_t *)&native_eth;
void test_wifi_event(unsigned kind);
void test_wifi_init(void);
bool test_start_wifi_event(unsigned kind);
void test_join_wifi_event(void);

static void complete_cell_event(unsigned kind)
{
    assert(!test_start_wifi_event(kind));
    test_join_wifi_event();
}

void test_before_server_result(bool authenticated)
{
    if (authenticated && lose_before_ready_result) {
        lose_before_ready_result = false;
        complete_cell_event(4);
    }
}

void test_before_manager_lock(void)
{
    if (loss_before_lock && !--loss_before_lock) complete_cell_event(4);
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
    native_pointer=p;
    /* Deliver the real Wi-Fi event after the simulated SDK setter wins the
     * native swap, but before the Manager can commit the route. */
    if (schedule && p == (esp_netif_t *)&native_sta) {
        schedule = 0;
        test_wifi_event(event_kind);
    }
    if (sta_cell_event && p == (esp_netif_t *)&native_sta) {
        unsigned event = sta_cell_event;
        sta_cell_event = 0;
        complete_cell_event(event);
    }
    return ESP_OK;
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
    if (eth_schedule == CELL_LOSS_BEFORE_COMMIT) complete_cell_event(4);
    if (eth_schedule == CELL_ABA_BEFORE_COMMIT) complete_cell_event(5);
    cas_armed = eth_schedule == EVENT_AT_CAS || eth_schedule == CELL_LOSS_AT_CAS;
    return ESP_OK;
}

void test_manager_cas_committed(void)
{
    if (!cas_armed) return;
    cas_armed = false;
    event_contended = test_start_wifi_event(eth_schedule == CELL_LOSS_AT_CAS ? 4 : event_kind);
}

esp_err_t event_journal_submit(uint16_t type, const void *body, size_t size, uint64_t time)
{
    test_assert_unlocked();
    if (type == RUNTIME_EVENT_SESSION) {
        cJSON *event = cJSON_ParseWithLength(body, size);
        assert(event);
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(event, "serverOnline"))) ++ready_audits;
        cJSON_Delete(event);
    }
    if (type != RUNTIME_EVENT_NETWORK) return base_event_journal_submit(type, body, size, time);
    cJSON *event = cJSON_ParseWithLength(body, size);
    assert(event);
    if (cJSON_GetObjectItemCaseSensitive(event, "candidate")->valueint == NETWORK_ETHERNET) {
        ++eth_audits;
        audit_epoch = (uint32_t)cJSON_GetObjectItemCaseSensitive(event, "generation")->valuedouble;
        if (eth_schedule == EVENT_AT_CAS || eth_schedule == CELL_LOSS_AT_CAS) test_join_wifi_event();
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
/* Test seam only: observe the request to release the idle native connection.
 * HOST-23 owns tests of actual HTTPS connection cleanup. */
static unsigned idle_release_calls;
void https_release_idle_connection(void)
{
    test_assert_unlocked();
    ++idle_release_calls;
}

static esp_err_t observed_cell_post(const char *url, const char *json, const char *auth,
                                   char *response, size_t capacity, int *status)
{
    test_assert_unlocked();
    assert(idle_release_calls == cell_calls + 1); /* once, before dispatch */
    return cell_post(url, json, auth, response, capacity, status);
}

static void ready_cell(void)
{
    schedule=0;restore_fail=false;native_pointer=(esp_netif_t *)&native_eth;
    test_wifi_event(0); /* real LOST_IP */
    set_cell_up(true);protocol=1;lease_ms=120000;
    network_manager_set_cell_transport(observed_cell_post);network_manager_refresh();
    assert(server_session_init()==ESP_OK);handshake();
    assert(network_manager_transport()==NETWORK_CELLULAR && network_manager_server_online());
    test_wifi_event(3); /* real GOT_IP */
}
static uint32_t ready_wifi(erp_gateway_command_t *command)
{
    eth_schedule = NO_ETH_EVENT;
    eth_epoch = 0;
    set_cell_up(false);
    restore_fail = false;
    restored_pointer = NULL;
    test_wifi_event(3);
    network_manager_refresh();
    assert(server_session_init() == ESP_OK);
    handshake();
    assert(network_manager_transport() == NETWORK_WIFI && network_manager_server_online());
    bool present;
    unsigned releases = idle_release_calls, cells = cell_calls;
    assert(erp_gateway_poll(command, &present) == ESP_OK && present && authorized(command));
    assert(idle_release_calls == releases && cell_calls == cells); /* Wi-Fi stays native */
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
        unsigned releases = idle_release_calls, cells = cell_calls;
        assert(erp_gateway_poll(&new_command, &present) == ESP_OK && present && authorized(&new_command));
        assert(idle_release_calls == releases && cell_calls == cells); /* Ethernet stays native */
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
        assert(!authorized(&old_command) && restores == prior_restores + 1);
        assert(native_pointer == (esp_netif_t *)&native_previous);
        assert(network_manager_state() == NETWORK_RECOVERING);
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

static void cellular_cutover(enum promotion_schedule mode, bool wifi_recovery)
{
    eth_schedule = NO_ETH_EVENT;
    eth_epoch = 0;
    ready_cell();
    uint32_t base = network_manager_generation();
    uint64_t revision = test_cell_revision();
    assert(test_authenticated_epoch() == base);
    erp_gateway_command_t old;
    bool present;
    assert(erp_gateway_poll(&old, &present) == ESP_OK && present && authorized(&old));
    char id[65];
    strcpy(id, server_session_id());
    unsigned prior_restores = restores;
    if (!wifi_recovery) native_pointer = (esp_netif_t *)&native_previous;
    esp_netif_t *previous = native_pointer;
    eth_schedule = mode;
    if (wifi_recovery) {
        advance_cell_time(60000000);
        sta_cell_event = 4;
    } else {
        eth_epoch = 57;
        event_contended = false;
    }
    esp_err_t result = server_session_tick(false, false, false);
    if (mode == CELL_LOSS_AT_CAS) {
        assert(result == ESP_OK && event_contended && network_manager_transport() == NETWORK_ETHERNET);
        assert(test_cell_revision() == revision + 1 && !network_manager_cellular_available());
        assert(network_manager_generation() == base + 1 && candidate_epoch == base + 1);
        assert(test_authenticated_epoch() == candidate_epoch && network_manager_state() == NETWORK_SERVER_READY);
        assert(server_session_generation() == candidate_epoch && server_session_ready() && network_manager_server_online());
        assert(!strcmp(server_session_id(), "ethernet-session") && !authorized(&old));
        assert(native_pointer == (esp_netif_t *)&native_eth && restores == prior_restores);
        puts("PASS Ethernet commits first, real Cellular publisher waits for mux, then loss preserves the new authorization");
    } else {
        bool aba = mode == CELL_ABA_BEFORE_COMMIT;
        assert(result == ESP_ERR_INVALID_STATE);
        assert(network_manager_transport() == NETWORK_CELLULAR && network_manager_state() == NETWORK_RECOVERING);
        assert(network_manager_generation() == base + 1 && test_authenticated_epoch() == 0);
        assert(test_cell_revision() == revision + (aba ? 2 : 1));
        assert(network_manager_cellular_available() == aba);
        assert(!network_manager_is_current(base + 1));
        assert(server_session_generation() == base && !strcmp(server_session_id(), id));
        assert(!server_session_ready() && !network_manager_server_online() && !authorized(&old));
        assert(!server_session_command_allowed(base + 1));
        assert(native_pointer == previous && restored_pointer == previous && restores == prior_restores + 1);
        printf("PASS Cellular %s before %s commit rejects candidate, suppresses stale authorization and restores captured pointer\n",
               aba ? "loss/renewal" : "loss", wifi_recovery ? "Wi-Fi" : "Ethernet");
    }
}

static void cellular_refresh_and_expiry(void)
{
    eth_schedule = NO_ETH_EVENT;
    eth_epoch = 0;
    ready_cell();
    set_cell_up(false);
    test_wifi_event(0);
    network_manager_refresh();
    assert(network_manager_transport() == NETWORK_NONE);
    set_cell_up(true);
    uint64_t revision = test_cell_revision();
    uint32_t before = network_manager_generation();
    esp_netif_t *previous = native_pointer;
    loss_before_lock = 2; /* After refresh has sampled ready, before its second lock. */
    network_manager_refresh();
    assert(loss_before_lock == 0 && test_cell_revision() == revision + 1);
    assert(network_manager_transport() == NETWORK_NONE && network_manager_generation() == before);
    assert(!network_manager_server_online() && test_authenticated_epoch() == 0 && native_pointer == previous);

    ready_cell();
    revision = test_cell_revision();
    before = network_manager_generation();
    now_us += 45000000; /* Expire without an observing read, then renew. */
    set_cell_up(true);
    assert(test_cell_revision() == revision + 2 && network_manager_cellular_available());
    assert(network_manager_generation() == before + 1 && test_authenticated_epoch() == 0);
    assert(!network_manager_is_current(before) && !network_manager_is_current(before + 1));
    assert(!server_session_ready() && !server_session_command_allowed(before));
    assert(network_manager_state() == NETWORK_RECOVERING && native_pointer == previous);
    test_wifi_event(0);
    network_manager_refresh();
    assert(network_manager_transport() == NETWORK_CELLULAR && network_manager_is_current(before + 2));
    assert(!network_manager_server_online() && !server_session_ready());

    ready_cell();
    revision = test_cell_revision();
    before = network_manager_generation();
    loss_before_lock = 1; /* Competing loss wins the result's common mux. */
    assert(!network_manager_server_result(before, true));
    assert(test_cell_revision() == revision + 1 && test_authenticated_epoch() == 0);
    assert(network_manager_generation() == before + 1 && network_manager_state() == NETWORK_RECOVERING);
    assert(!network_manager_server_online() && !server_session_command_allowed(before));
    puts("PASS stale refresh snapshot, unobserved expiry/renewal and loss-first server result cannot install old authority");
}

static void cellular_ack_loss(void)
{
    ready_cell();
    assert(server_session_init() == ESP_OK);
    assert(server_session_tick(false, false, false) == ESP_OK && !server_session_ready());
    uint32_t base = network_manager_generation();
    unsigned audits = ready_audits;
    lose_before_ready_result = true;
    assert(server_session_tick(false, false, false) == ESP_ERR_INVALID_STATE);
    assert(!lose_before_ready_result && ready_audits == audits);
    assert(network_manager_transport() == NETWORK_CELLULAR && network_manager_state() == NETWORK_RECOVERING);
    assert(network_manager_generation() == base + 1 && test_authenticated_epoch() == 0);
    assert(!server_session_ready() && !server_session_command_allowed(base));
    assert(!network_manager_server_online() && !strcmp(server_session_id(), "server-session"));
    puts("PASS accepted wire ACK followed by loss cannot publish Manager authentication or a successful Session audit");
}

static void refresh_default_transactions(void)
{
    for (unsigned previous_kind = 0; previous_kind < 3; ++previous_kind) {
        erp_gateway_command_t old;
        uint32_t base = ready_wifi(&old);
        const bool missing = previous_kind == 2;
        esp_netif_t *before = missing ? NULL :
            (esp_netif_t *)(previous_kind == 0 ? &native_sta : &native_previous);
        native_pointer = before;
        unsigned prior_restores = restores, errors = restore_errors;
        network_manager_invalidate(); /* Fresh physical route can now be selected. */
        eth_epoch = 71;
        eth_schedule = FAIL_ETHERNET_SETTER;
        network_manager_refresh();
        assert(network_manager_transport() == NETWORK_WIFI && native_pointer == before);
        assert(restores == prior_restores && restore_errors == errors && !authorized(&old));

        eth_epoch = 72; /* Fresh lease resets the setter backoff. */
        eth_schedule = DROP_ETHERNET;
        restore_fail = previous_kind == 1;
        network_manager_refresh();
        assert(network_manager_transport() == NETWORK_WIFI);
        assert(!network_manager_server_online() && !server_session_ready() && !authorized(&old));
        if (missing || restore_fail) {
            assert(native_pointer == (esp_netif_t *)&native_eth && restore_errors == errors + 1);
            assert(!network_manager_is_current(network_manager_generation()));
        } else {
            assert(native_pointer == before && restore_errors == errors);
        }
        assert(network_manager_generation() > base);
        restore_fail = false;
        eth_schedule = NO_ETH_EVENT;
        network_manager_refresh();
        if (missing || previous_kind == 1) assert(native_pointer == (esp_netif_t *)&native_sta);
        handshake();
        assert(network_manager_server_online() && !authorized(&old));
    }
    puts("PASS refresh setter failure, success then stale Ethernet lease, captured pointer rollback, rollback failure and NULL recovery");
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
        unsigned releases = idle_release_calls, cells = cell_calls;
        assert(erp_gateway_poll(&command,&present)==ESP_OK && present && authorized(&command));
        assert(idle_release_calls == releases + 1 && cell_calls == cells + 1);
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
        cellular_cutover(CELL_LOSS_BEFORE_COMMIT, false);
        cellular_cutover(CELL_ABA_BEFORE_COMMIT, false);
        cellular_cutover(CELL_LOSS_BEFORE_COMMIT, true);
        cellular_cutover(CELL_LOSS_AT_CAS, false);
        cellular_refresh_and_expiry();
        cellular_ack_loss();
        refresh_default_transactions();
        assert(cell_calls > 0 && idle_release_calls == cell_calls);
        puts("PASS idle HTTPS release seam: once before Cellular dispatch; zero for Wi-Fi/Ethernet polls");
    }
    return 0;
}
