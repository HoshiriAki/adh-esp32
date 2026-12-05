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
int64_t esp_timer_get_time(void) { return 1000; }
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
esp_err_t event_journal_submit(uint16_t type,const void *body,size_t len,uint64_t uptime)
{ (void)type;(void)body;(void)len;(void)uptime;return ESP_OK; }
void https_release_idle_connection(void) {}
esp_err_t https_post(const char *u,const char *j,const char *a,char *r,size_t n,int *s)
{ (void)u;(void)j;(void)a;(void)r;(void)n;(void)s;assert(!"no HTTP in manager-only limit test");return ESP_FAIL; }

#if CONFIG_CAB_ETHERNET_CELLULAR_ONLY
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
