/* Separate TU: precondition only the real static generation, no prod hooks or
 * copied manager logic. Session's two-ACK admission is covered by the full test. */
#include <assert.h>
#include <stdio.h>
#include "../main/network_manager.c"

struct esp_netif_obj { unsigned tag; };
static esp_netif_t fake_default;
esp_netif_t *esp_netif_get_default_netif(void) { return &fake_default; }
esp_err_t esp_netif_set_default_netif(esp_netif_t *netif) { assert(netif==&fake_default);return ESP_OK; }
static uint32_t fake_wifi=1, fake_eth;
static unsigned setter_calls, wifi_setter_calls;
static int64_t test_clock_us = 1000;
int64_t esp_timer_get_time(void) { return test_clock_us; }
uint32_t wifi_link_session(void) { return fake_wifi; }
void wifi_link_session_lock(void) {}
void wifi_link_session_unlock(void) {}
uint32_t wifi_link_session_locked(void) { return fake_wifi; }
uint32_t ethernet_link_session(void) { return fake_eth; }
uint32_t ethernet_link_session_locked(void) { return fake_eth; }
void ethernet_link_session_lock(void) {}
void ethernet_link_session_unlock(void) {}
esp_err_t wifi_link_make_default(void) { ++wifi_setter_calls;return ESP_OK; }
esp_err_t ethernet_link_make_default(void) { ++setter_calls;return ESP_OK; }
static unsigned failure_events, summary_events;
esp_err_t event_journal_submit(uint16_t type,const void *body,size_t len,uint64_t uptime)
{
    (void)type;(void)len;(void)uptime;
    if (strstr(body, "wired_request_failed")) {
        assert(strstr(body, "\"stage\":\"read\""));
        ++failure_events;
    }
    if (strstr(body, "wired_poll_summary")) ++summary_events;
    return ESP_OK;
}
void https_release_idle_connection(void) {}
esp_err_t https_post(const char *u,const char *j,const char *a,char *r,size_t n,int *s)
{ (void)u;(void)j;(void)a;(void)r;(void)n;*s=0;return ESP_ERR_TIMEOUT; }
#if CONFIG_CAB_ETHERNET_ONLY
int64_t server_session_retry_until(uint32_t epoch) { (void)epoch; return 0; }
static unsigned success_attempt;
static unsigned route_attempts;
static char first_path[128], first_body[96];
esp_err_t https_post_observed_until(const char *u,const char *j,const char *a,char *r,size_t n,int *s,https_diagnostics_t *diag, int64_t limit)
{
    (void)limit;
    ++route_attempts;
    if(success_attempt && route_attempts>1) assert(!strcmp(u,first_path) && !strcmp(j,first_body));
    if (success_attempt && route_attempts==success_attempt) {
        assert(!strcmp(u,first_path) && !strcmp(j,first_body));
        *diag=(https_diagnostics_t){.stage="http_complete"};*s=200;
        return ESP_OK;
    }
    snprintf(first_path,sizeof first_path,"%s",u);
    snprintf(first_body,sizeof first_body,"%s",j);
    *diag = (https_diagnostics_t){.stage = "read", .reused = true};
    return https_post(u,j,a,r,n,s);
}
#endif

#if CONFIG_CAB_ETHERNET_ONLY
int main(void)
{
    fake_wifi = 1; /* physical provisioning can leave a temporary STA lease */
    network_manager_set_cell_transport(https_post);
    network_manager_publish_cellular(true);
    network_manager_refresh();
    assert(!network_manager_cellular_available() && network_manager_transport() == NETWORK_NONE);
    fake_eth = 9;
    network_manager_refresh();
    assert(network_manager_transport() == NETWORK_ETHERNET && !wifi_setter_calls);
    const uint32_t epoch = network_manager_generation();
    assert(network_manager_server_result(epoch, true));
    {
        char response[16];int status;
        const char *paths[]={"https://example.org/api/poll","https://example.org/commands/42/result"};
        const char *bodies[]={"{\"claimRequestId\":\"test\"}","{\"outcome\":\"accepted\"}"};
        for(unsigned i=0;i<2;i++){
            route_attempts=0;success_attempt=3;
            assert(network_manager_post(paths[i],bodies[i],"key",response,sizeof response,&status)==ESP_OK);
            assert(route_attempts==3 && status==200 && network_manager_is_current(epoch));
            network_wired_failure_t last = network_manager_last_wired_failure();
            assert(!strcmp(last.request, i ? "result" : "poll") && !strcmp(last.stage,"read"));
            assert(last.reused && last.retries == 2);
            route_attempts=0;success_attempt=1;
            assert(network_manager_post(paths[i],bodies[i],"key",response,sizeof response,&status)==ESP_OK);
            assert(network_manager_last_wired_failure().retries == 2); /* successful new call retains evidence */
        }
        route_attempts=0;success_attempt=0;
        assert(network_manager_post("https://example.org/api/events","{}","key",response,sizeof response,&status)==ESP_ERR_TIMEOUT);
        assert(route_attempts==1 && network_manager_is_current(epoch));
        route_attempts=0;
        assert(network_manager_post(paths[0],bodies[0],"key",response,sizeof response,&status)==ESP_ERR_TIMEOUT);
        assert(route_attempts==3 && !network_manager_is_current(epoch));
        test_clock_us+=1000000;network_manager_refresh();
        assert(network_manager_server_result(network_manager_generation(),true));
    }
    /* Isolated failures once accumulated to 60 s on this same link.
     * After each real handshake the next loss must start at one second. */
    for (unsigned i = 0; i < 12; ++i) {
        char body[16]; int status = 0;
        assert(network_manager_post("https://example.org/api/poll", "{}", "key", body, sizeof body, &status) == ESP_ERR_TIMEOUT);
        network_manager_note_poll(false);
        assert(!network_manager_poll_stalled((unsigned)(test_clock_us/1000000),45) && failure_events == 1);
        assert(network_manager_transport() == NETWORK_NONE);
        test_clock_us += 999999;
        network_manager_refresh();
        assert(network_manager_transport() == NETWORK_NONE);
        ++test_clock_us;
        network_manager_refresh();
        assert(network_manager_transport() == NETWORK_ETHERNET);
        assert(network_manager_server_result(network_manager_generation(), true));
        network_manager_note_poll(true);
        assert(!network_manager_poll_stalled((unsigned)(test_clock_us/1000000),45));
    }
    test_clock_us = 100000000;
    network_manager_note_poll(false);
    assert(!network_manager_poll_stalled(146, 45)); /* A lone loss never qualifies. */
    test_clock_us = 130000000; network_manager_note_poll(false);
    test_clock_us = 147000000; network_manager_note_poll(false);
    assert(network_manager_poll_stalled(147,45));
    network_manager_note_poll(true);
    assert(!network_manager_poll_stalled(148,45));
    test_clock_us = 450000000;
    record_wired_request("poll", test_clock_us-500000, ESP_OK,200,&(https_diagnostics_t){0});
    assert(summary_events == 1);
    fake_eth = 0;
    network_manager_refresh();
    assert(network_manager_transport() == NETWORK_NONE && !network_manager_server_online());
    fake_eth = 10;
    network_manager_refresh();
    assert(network_manager_transport() == NETWORK_ETHERNET && network_manager_generation() != epoch);
    puts("PASS wired-only profile ignores modem and Wi-Fi, drops stale Ethernet and reconnects");
    return 0;
}
#elif CONFIG_CAB_ETHERNET_CELLULAR_ONLY
int main(void)
{
    network_ethernet_promotion_t promotion;
    /* Manual provisioning may temporarily leave a real Wi-Fi session. */
    fake_wifi=1;
    network_manager_refresh();
    assert(network_manager_transport()==NETWORK_NONE);
    network_manager_set_cell_transport(https_post);
    network_manager_publish_cellular(true);
    network_manager_refresh();
    assert(network_manager_transport()==NETWORK_CELLULAR);
    uint32_t base=network_manager_generation();
    network_manager_server_result(base,true);
    assert(!network_manager_wifi_recovery_due());
    assert(!network_manager_confirm_wifi_recovery(base,fake_wifi));
    assert(wifi_setter_calls==0);
    fake_eth=9;
    network_manager_refresh();
    assert(network_manager_transport()==NETWORK_CELLULAR && network_manager_server_online());
    assert(network_manager_ethernet_recovery_due());
    assert(network_manager_confirm_ethernet_recovery(base,fake_eth,&promotion));
    assert(network_manager_transport()==NETWORK_ETHERNET);
    fake_eth=0;
    network_manager_refresh();
    assert(network_manager_transport()==NETWORK_CELLULAR);
    puts("PASS field route excludes Wi-Fi, promotes qualified Ethernet and falls back to cellular");
    return 0;
}
#else
int main(void)
{
    network_ethernet_promotion_t promotion;
    network_manager_refresh();assert(network_manager_transport()==NETWORK_WIFI);
    uint32_t base=network_manager_generation();network_manager_server_result(base,true);
    assert(network_manager_server_online());
    fake_eth=9;unsigned calls=setter_calls;
    assert(!network_manager_confirm_ethernet_recovery(0,9, &promotion));
    assert(!network_manager_confirm_ethernet_recovery(base,0, &promotion));
    fake_eth=10;assert(!network_manager_confirm_ethernet_recovery(base,9, &promotion));
    fake_eth=0;assert(!network_manager_confirm_ethernet_recovery(base,9, &promotion));
    assert(setter_calls==calls && network_manager_generation()==base && network_manager_server_online());
    fake_eth=9;network_manager_invalidate();
    assert(!network_manager_confirm_ethernet_recovery(base,9, &promotion) && setter_calls==calls);
    network_manager_server_result(base,true);assert(!network_manager_server_online());
    puts("PASS real manager rejects zero/replaced/lost link epochs and invalidated global generation before default setter");

    /* WiFi recovery is strictly cellular -> WiFi, never WiFi -> WiFi or ETH. */
    unsigned wifi_calls=wifi_setter_calls;
    base=network_manager_generation();
    assert(!network_manager_confirm_wifi_recovery(base,fake_wifi));
    fake_eth=0;fake_wifi=0;
    network_manager_set_cell_transport(https_post);network_manager_publish_cellular(true);network_manager_refresh();
    assert(network_manager_transport()==NETWORK_CELLULAR);
    fake_wifi=3;network_manager_refresh();base=network_manager_generation();
    network_manager_server_result(base,true);
    assert(!network_manager_confirm_wifi_recovery(0,3));
    assert(!network_manager_confirm_wifi_recovery(base,0));
    assert(!network_manager_confirm_wifi_recovery(base,2));
    fake_wifi=0;assert(!network_manager_confirm_wifi_recovery(base,3));fake_wifi=3;
    network_manager_invalidate();assert(!network_manager_confirm_wifi_recovery(base,3));
    assert(wifi_setter_calls==wifi_calls);
    atomic_store(&generation,UINT32_MAX);
    network_manager_server_result(UINT32_MAX,true);
    assert(!network_manager_confirm_wifi_recovery(UINT32_MAX,3));
    assert(network_manager_server_online() && wifi_setter_calls==wifi_calls);
    atomic_store(&generation,UINT32_MAX-1);
    assert(network_manager_confirm_wifi_recovery(UINT32_MAX-1,3));
    assert(wifi_setter_calls==wifi_calls+1 && network_manager_generation()==UINT32_MAX);
    assert(network_manager_transport()==NETWORK_WIFI && !network_manager_server_online());
    puts("PASS WiFi recovery rejects nonCell/zero/stale/lost epochs and base generation without setter; MAX rejected, MAX-1 commits exactly MAX");
    fake_eth=9;

    /* Test fixture sets ONLY the existing static counter; link/current/auth are
     * established through real manager APIs, not replacement implementation. */
    atomic_store(&generation,UINT32_MAX-1);
    network_manager_server_result(UINT32_MAX-1,true);
    assert(network_manager_is_current(UINT32_MAX-1) && network_manager_server_online());
    assert(network_manager_confirm_ethernet_recovery(UINT32_MAX-1,9, &promotion));
    assert(setter_calls==calls+1 && network_manager_generation()==UINT32_MAX);
    assert(network_manager_transport()==NETWORK_ETHERNET && network_manager_is_current(UINT32_MAX));
    assert(!network_manager_server_online());
    network_manager_server_result(UINT32_MAX,true);assert(network_manager_server_online());
    network_manager_publish_cellular(false);
    assert(network_manager_generation()==UINT32_MAX && network_manager_server_online());
    calls=setter_calls;
    assert(!network_manager_confirm_ethernet_recovery(UINT32_MAX,9, &promotion));
    assert(setter_calls==calls && network_manager_generation()==UINT32_MAX && network_manager_server_online());
    puts("PASS real manager last permitted candidate promotes MAX-1 to MAX; base MAX rejected without setter or wrap");

    network_manager_invalidate();assert(network_manager_generation()==0 && !network_manager_server_online());
    for (unsigned i=0;i<8;++i) {
        network_manager_invalidate();network_manager_refresh();
        network_manager_server_result(UINT32_MAX,true);
        network_manager_server_result(UINT32_MAX-1,true);
        network_manager_server_result(0,true);
        assert(network_manager_generation()==0 && !network_manager_is_current(UINT32_MAX) && !network_manager_is_current(0));
        assert(!network_manager_server_online() && !network_manager_confirm_ethernet_recovery(UINT32_MAX,9, &promotion));
        assert(!network_manager_confirm_ethernet_recovery(0,9, &promotion));
        /* New physical epochs/route changes cannot restore an exhausted global generation. */
        fake_eth=i%2?0:10+i;fake_wifi=i%2?2+i:0;
    }
    assert(setter_calls>=calls); /* refresh may select physical default, not authorization */
    puts("PASS real manager invalidate MAX->0 locks out; repeat invalidate/refresh/link replacement/late server_result cannot revive authorization");
    return 0;
}

#endif
