/* Compile the production implementation, not a reimplemented state machine. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdatomic.h>
#include "../main/network_manager.h"
#include "fake_sdk.h"
#include "../main/ethernet_link.c"
const char *ETH_EVENT = "eth", *IP_EVENT = "ip";
static int resources, step, fail_at, calls, defaults, same_mac, stop_fail, uninstall_fail, fence_fail;
static int bus_live, isr_live, handlers_live, netif_live, isr_borrow, reset_releases;
static int remove_callback_fail;
static _Thread_local bool in_tcpip;
static _Atomic int64_t fake_us;
static esp_netif_t prior_default;
static esp_netif_t *default_netif = &prior_default;
static netif_ext_callback_t *ext_live;
static bool fail(void) { ++calls; return ++step == fail_at; }
static void *allocate(size_t n) { if (fail()) return NULL; ++resources; return calloc(1,n); }
static void release(void *p) { assert(p); --resources; free(p); }
/* Real host synchronization. The firmware owns the production state-lock
 * call sites and event transitions; only FreeRTOS/ESP-IDF boundaries are faked. */
static portMUX_TYPE test_wifi_mux = portMUX_INITIALIZER_UNLOCKED;
static _Thread_local portMUX_TYPE *held_muxes[2];
static _Thread_local unsigned held_count;

typedef struct {
    pthread_t thread;
    void (*run)(void);
    bool contended, finished;
} race_job_t;

static _Thread_local race_job_t *running_job;
#if CONFIG_CAB_ETHERNET_W5500 && CONFIG_CAB_ETHERNET_HARDWARE_CONFIRMED
static bool race_at_promotion, arm_promotion_after_setter;
static void start_promotion_race(void);
#endif
static pthread_mutex_t schedule_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t schedule_change = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t tcpip_core = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t default_event_loop = PTHREAD_MUTEX_INITIALIZER;

static void announce(void) { assert(!pthread_cond_broadcast(&schedule_change)); }

static void observed_lock(pthread_mutex_t *mutex)
{
    int status = pthread_mutex_trylock(mutex);
    if (status == EBUSY) {
        if (running_job) {
            assert(!pthread_mutex_lock(&schedule_lock));
            running_job->contended = true;
            announce();
            assert(!pthread_mutex_unlock(&schedule_lock));
        }
        assert(!pthread_mutex_lock(mutex));
    } else assert(status == 0);
}

void test_port_enter(portMUX_TYPE *mux)
{
    /* The only nested production order is Wi-Fi followed by Ethernet. */
    assert(!held_count || (held_count == 1 && held_muxes[0] == &test_wifi_mux &&
                           mux != &test_wifi_mux));
    observed_lock(mux);
    held_muxes[held_count++] = mux;
#if CONFIG_CAB_ETHERNET_W5500 && CONFIG_CAB_ETHERNET_HARDWARE_CONFIRMED
    if (held_count == 2 && race_at_promotion) start_promotion_race();
#endif
}

void test_port_exit(portMUX_TYPE *mux)
{
    assert(held_count && held_muxes[held_count - 1] == mux);
    --held_count;
    assert(!pthread_mutex_unlock(mux));
}

static void sdk_unlocked(void) { assert(!held_count); }

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t change;
    unsigned bits;
} event_group_t;

static bool queued_fences;
static unsigned fence_posts, fence_waits;
static uint32_t posted_fence;
typedef struct { esp_event_base_t base; fake_handler_t cb; void *arg; } registration_t;
static registration_t *fence_reg, *eth_reg, *ip_reg;

EventGroupHandle_t xEventGroupCreate(void)
{
    sdk_unlocked();
    event_group_t *group = allocate(sizeof *group);
    if (group) {
        assert(!pthread_mutex_init(&group->mutex, NULL));
        assert(!pthread_cond_init(&group->change, NULL));
    }
    return group;
}

void vEventGroupDelete(EventGroupHandle_t p)
{
    sdk_unlocked();
    event_group_t *group = p;
    assert(!pthread_cond_destroy(&group->change));
    assert(!pthread_mutex_destroy(&group->mutex));
    release(group);
}

unsigned xEventGroupSetBits(EventGroupHandle_t p, unsigned b)
{
    sdk_unlocked();
    event_group_t *group = p;
    assert(!pthread_mutex_lock(&group->mutex));
    unsigned bits = group->bits |= b;
    assert(!pthread_cond_signal(&group->change));
    assert(!pthread_mutex_unlock(&group->mutex));
    return bits;
}

unsigned xEventGroupClearBits(EventGroupHandle_t p, unsigned b)
{
    sdk_unlocked();
    event_group_t *group = p;
    assert(!pthread_mutex_lock(&group->mutex));
    unsigned prior = group->bits;
    group->bits &= ~b;
    assert(!pthread_mutex_unlock(&group->mutex));
    return prior;
}

unsigned xEventGroupWaitBits(EventGroupHandle_t p, unsigned b, int clear, int all, unsigned ticks)
{
    sdk_unlocked();
    event_group_t *group = p;
    assert(queued_fences && !all && ticks);
    assert(!pthread_mutex_lock(&group->mutex));
    assert(!pthread_mutex_lock(&schedule_lock));
    ++fence_waits;
    announce();
    assert(!pthread_mutex_unlock(&schedule_lock));
    while (!(group->bits & b)) assert(!pthread_cond_wait(&group->change, &group->mutex));
    unsigned bits = group->bits;
    if (clear) group->bits &= ~b;
    assert(!pthread_mutex_unlock(&group->mutex));
    return bits;
}

static registration_t **event_registration(esp_event_base_t base)
{
    return base == ETH_EVENT ? &eth_reg : base == IP_EVENT ? &ip_reg : &fence_reg;
}

esp_err_t esp_event_handler_instance_register(esp_event_base_t b, int id, fake_handler_t f,
                                             void *a, void **out)
{
    (void)id;
    sdk_unlocked();
    registration_t *r = allocate(sizeof *r);
    if (!r) return ESP_FAIL;
    *r = (registration_t){b, f, a};
    *out = r;
    assert(!pthread_mutex_lock(&default_event_loop));
    registration_t **slot = event_registration(b);
    assert(!*slot);
    *slot = r;
    ++handlers_live;
    assert(!pthread_mutex_unlock(&default_event_loop));
    return ESP_OK;
}

esp_err_t esp_event_handler_instance_unregister(esp_event_base_t b, int i, void *p)
{
    (void)i;
    sdk_unlocked();
    /* Like IDF dispatch's mutex, removing an instance waits out active callbacks. */
    assert(!pthread_mutex_lock(&default_event_loop));
    registration_t **slot = event_registration(b);
    assert(*slot == p);
    *slot = NULL;
    --handlers_live;
    release(p);
    assert(!pthread_mutex_unlock(&default_event_loop));
    return ESP_OK;
}

static bool dispatch(esp_event_base_t base, int id, void *data)
{
    assert(!pthread_mutex_lock(&default_event_loop));
    registration_t *r = *event_registration(base);
    bool handled = r != NULL;
    if (handled) r->cb(r->arg, base, id, data);
    assert(!pthread_mutex_unlock(&default_event_loop));
    return handled;
}

esp_err_t esp_event_post(esp_event_base_t b, int id, const void *p, size_t n, unsigned ticks)
{
    sdk_unlocked();
    if (fence_fail) return ESP_ERR_TIMEOUT;
    assert(!id && n == sizeof posted_fence && ticks);
    uint32_t token;
    memcpy(&token, p, sizeof token);
    if (queued_fences) {
        assert(!pthread_mutex_lock(&schedule_lock));
        posted_fence = token;
        ++fence_posts;
        announce();
        assert(!pthread_mutex_unlock(&schedule_lock));
    } else assert(dispatch(b, id, &token));
    return ESP_OK;
}

int64_t esp_timer_get_time(void) { return atomic_fetch_add(&fake_us, 100000) + 100000; }

esp_err_t esp_netif_tcpip_exec(esp_netif_callback_fn fn, void *ctx)
{
    sdk_unlocked();
    assert(!in_tcpip);
    observed_lock(&tcpip_core);
    esp_err_t error = ESP_FAIL;
    if (!(ext_live ? remove_callback_fail : fail())) {
        in_tcpip = true;
        error = fn(ctx);
        in_tcpip = false;
    }
    assert(!pthread_mutex_unlock(&tcpip_core));
    return error;
}
void *esp_netif_get_netif_impl(esp_netif_t *n) {assert(in_tcpip&&n);return fail()?NULL:&n->impl;}
void netif_add_ext_callback(netif_ext_callback_t *c,netif_ext_callback_fn fn) {assert(in_tcpip&&!ext_live);c->callback_fn=fn;ext_live=c;++resources;}
void netif_remove_ext_callback(netif_ext_callback_t *c) {assert(in_tcpip&&ext_live==c);ext_live=NULL;--resources;}

esp_netif_t *esp_netif_new(const esp_netif_config_t *c) { assert(c->base->route_prio<10);esp_netif_t *p=allocate(sizeof *p);if(p)++netif_live;return p; }
void esp_netif_destroy(esp_netif_t *p) { assert(!ext_live&&!in_tcpip);if (default_netif == p) default_netif = &prior_default;--netif_live;release(p); }
esp_err_t esp_netif_attach(esp_netif_t *n,void *g) {assert(n&&g);return fail()?ESP_FAIL:ESP_OK;}
void esp_netif_action_stop(void *n,esp_event_base_t b,int32_t id,void *p) { (void)b;(void)id;(void)p;assert(n); }
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t *n,char *p) {assert(n);strcpy(p,"en0");return ESP_OK;}
esp_netif_t *esp_netif_get_default_netif(void) { sdk_unlocked(); return default_netif; }
esp_err_t esp_netif_set_default_netif(esp_netif_t *n)
{
    sdk_unlocked();
    assert(n);
    default_netif = n;
#if CONFIG_CAB_ETHERNET_W5500 && CONFIG_CAB_ETHERNET_HARDWARE_CONFIRMED
    if (arm_promotion_after_setter) {
        arm_promotion_after_setter = false;
        race_at_promotion = true;
    }
#endif
    ++defaults;
    return ESP_OK;
}
esp_err_t spi_bus_initialize(int h,const spi_bus_config_t *b,int dma) {assert(h==SPI2_HOST&&b->quadwp_io_num==-1&&dma==SPI_DMA_CH_AUTO);if(fail())return ESP_FAIL;++bus_live;++resources;return ESP_OK;}
esp_err_t spi_bus_free(int h) {assert(h==SPI2_HOST&&bus_live);--bus_live;--resources;return ESP_OK;}
esp_err_t gpio_install_isr_service(int f) {assert(f==0);if(fail())return ESP_FAIL;if(isr_borrow)return ESP_ERR_INVALID_STATE;++isr_live;++resources;return ESP_OK;}
void gpio_uninstall_isr_service(void) {assert(isr_live);--isr_live;--resources;}
esp_err_t gpio_isr_handler_remove(int p) {(void)p;return ESP_OK;}
esp_err_t gpio_reset_pin(int p) {if(p==CONFIG_CAB_ETHERNET_RESET_GPIO)++reset_releases;return ESP_OK;}
esp_err_t esp_read_mac(uint8_t *p,int t) {if(fail())return ESP_FAIL;memset(p,0,6);p[0]=2;p[5]=same_mac?1:t+1;return ESP_OK;}
static esp_err_t mac_del(esp_eth_mac_t *p) {release(p);return ESP_OK;}
static esp_err_t phy_del(esp_eth_phy_t *p) {release(p);return ESP_OK;}
esp_eth_mac_t *esp_eth_mac_new_w5500(const eth_w5500_config_t *c,const eth_mac_config_t *m)
{ (void)m; assert(c->spi_host_id==SPI2_HOST);assert(c->int_gpio_num==CONFIG_CAB_ETHERNET_INT_GPIO);assert(c->poll_period_ms==(c->int_gpio_num<0?20u:0u));esp_eth_mac_t *p=allocate(sizeof *p);if(p)p->del=mac_del;return p; }
esp_eth_phy_t *esp_eth_phy_new_w5500(const eth_phy_config_t *c) {assert(c->reset_gpio_num==CONFIG_CAB_ETHERNET_RESET_GPIO);esp_eth_phy_t *p=allocate(sizeof *p);if(p)p->del=phy_del;return p;}
esp_err_t esp_eth_driver_install(const esp_eth_config_t *c,void **out) {assert(c->mac&&c->phy);*out=allocate(1);return *out?ESP_OK:ESP_FAIL;}
esp_err_t esp_eth_driver_uninstall(void *p) {if(uninstall_fail)return ESP_FAIL;release(p);return ESP_OK;}
esp_err_t esp_eth_start(void *p) {assert(p);return fail()?ESP_FAIL:ESP_OK;}
esp_err_t esp_eth_stop(void *p) {assert(p);return stop_fail?ESP_FAIL:ESP_OK;}
esp_err_t esp_eth_ioctl(void *p,int c,void *m) {assert(p&&m&&c==ETH_CMD_S_MAC_ADDR);return fail()?ESP_FAIL:ESP_OK;}
void *esp_eth_new_netif_glue(void *p) {assert(p);return allocate(1);}
esp_err_t esp_eth_del_netif_glue(void *p) {release(p);return ESP_OK;}
#if CONFIG_CAB_ETHERNET_W5500 && CONFIG_CAB_ETHERNET_HARDWARE_CONFIRMED
static void eth(int id) { event_handler(NULL,ETH_EVENT,id,&driver); }
static void queued_ip(int id,uint32_t v) { ip_event_got_ip_t e={.esp_netif=netif,.ip_info={.ip={htonl(v)},.netmask={htonl(0xffffff00)},.gw={htonl(0x0a000001)}}};event_handler(NULL,IP_EVENT,id,&e); }
/* Model native netif_set_addr: settings are already applied when callback runs,
 * ahead of queued IP events. No IP_EVENT_ETH_LOST_IP until the 120s timer. */
static bool pause_tcpip_callback, tcpip_callback_paused;

static bool test_dhcp_supplied, test_native_link = true;
bool test_lwip_link_up(const struct netif *impl)
{
    assert(in_tcpip && impl == &netif->impl);
    sdk_unlocked();
    return test_native_link;
}
uint8_t dhcp_supplied_address(const struct netif *impl)
{
    assert(in_tcpip && impl == &netif->impl);
    sdk_unlocked();
    return test_dhcp_supplied;
}

static void live_ipv4_settings(uint32_t ip, uint32_t mask, uint32_t gateway)
{
    sdk_unlocked();
    observed_lock(&tcpip_core);
    struct netif *n = &netif->impl;
    netif_nsc_reason_t reason = 0;
    if (n->ip.addr != htonl(ip)) reason |= LWIP_NSC_IPV4_ADDRESS_CHANGED;
    if (n->netmask.addr != htonl(mask)) reason |= LWIP_NSC_IPV4_NETMASK_CHANGED;
    if (n->gw.addr != htonl(gateway)) reason |= LWIP_NSC_IPV4_GATEWAY_CHANGED;
    n->ip.addr = htonl(ip);
    n->netmask.addr = htonl(mask);
    n->gw.addr = htonl(gateway);
    if (reason) reason |= LWIP_NSC_IPV4_SETTINGS_CHANGED;
    if (ip) reason |= LWIP_NSC_IPV4_ADDR_VALID;
    assert(ext_live && !in_tcpip);
    in_tcpip = true;
    assert(!pthread_mutex_lock(&schedule_lock));
    if (pause_tcpip_callback) {
        tcpip_callback_paused = true;
        announce();
        while (pause_tcpip_callback) assert(!pthread_cond_wait(&schedule_change, &schedule_lock));
    }
    assert(!pthread_mutex_unlock(&schedule_lock));
    ext_live->callback_fn(n, reason, NULL);
    in_tcpip = false;
    assert(!pthread_mutex_unlock(&tcpip_core));
}

static void notify_single_ipv4_field(netif_nsc_reason_t reason)
{
    assert(!pthread_mutex_lock(&tcpip_core));
    in_tcpip = true;
    ext_live->callback_fn(&netif->impl, reason, NULL);
    in_tcpip = false;
    assert(!pthread_mutex_unlock(&tcpip_core));
}

static void live_ipv4(uint32_t ip) { live_ipv4_settings(ip, 0xffffff00, 0x0a000001); }
static void ip(int id,uint32_t v) {live_ipv4(v);queued_ip(id,v);}
static void clean(void) { assert(!resources&&!bus_live&&!isr_live&&!handlers_live&&!netif_live);assert(!ethernet_link_session()); }
static void *run_race_job(void *opaque)
{
    race_job_t *job = opaque;
    running_job = job;
    job->run();
    running_job = NULL;
    assert(!pthread_mutex_lock(&schedule_lock));
    job->finished = true;
    announce();
    assert(!pthread_mutex_unlock(&schedule_lock));
    return NULL;
}

static void start_race_job(race_job_t *job, void (*run)(void))
{
    *job = (race_job_t){.run = run};
    assert(!pthread_create(&job->thread, NULL, run_race_job, job));
}

static void wait_contended(race_job_t *job)
{
    assert(!pthread_mutex_lock(&schedule_lock));
    while (!job->finished && !job->contended)
        assert(!pthread_cond_wait(&schedule_change, &schedule_lock));
    assert(job->contended && !job->finished);
    assert(!pthread_mutex_unlock(&schedule_lock));
}

static void join_race_job(race_job_t *job) { assert(!pthread_join(job->thread, NULL)); }

static void lose_link(void)
{
    esp_eth_handle_t active_driver = driver;
    assert(dispatch(ETH_EVENT, ETHERNET_EVENT_DISCONNECTED, &active_driver));
}

static void lose_ip(void) { live_ipv4(0); }
static void change_netmask(void) { live_ipv4_settings(0x0a000002, 0xffff0000, 0x0a000001); }
static void change_gateway(void) { live_ipv4_settings(0x0a000002, 0xffffff00, 0x0a000004); }

static race_job_t promotion_event;
static uint32_t test_wifi_epoch;

void wifi_link_session_lock(void) { test_port_enter(&test_wifi_mux); }
void wifi_link_session_unlock(void) { test_port_exit(&test_wifi_mux); }
uint32_t wifi_link_session(void) { return test_wifi_epoch; }
uint32_t wifi_link_session_locked(void) { return test_wifi_epoch; }
esp_err_t wifi_link_make_default(void) { return esp_netif_set_default_netif(&prior_default); }

esp_err_t event_journal_submit(uint16_t type, const void *body, size_t len, uint64_t time)
{
    sdk_unlocked();
    (void)type; (void)body; (void)len; (void)time;
    return ESP_OK;
}

void https_release_idle_connection(void) {}
esp_err_t https_post(const char *url, const char *json, const char *auth, char *out, size_t n, int *status)
{
    (void)url; (void)json; (void)auth; (void)out; (void)n; (void)status;
    assert(!"Manager lock test must not send");
    return ESP_FAIL;
}

static void start_promotion_race(void)
{
    assert(held_count == 2);
    race_at_promotion = false;
    start_race_job(&promotion_event, lose_ip);
    wait_contended(&promotion_event);
}

static void manager_driver_promotion(void)
{
    assert(ethernet_link_start() == ESP_OK);
    test_wifi_epoch = 7;
    network_manager_refresh();
    uint32_t base = network_manager_generation();
    assert(network_manager_transport() == NETWORK_WIFI && network_manager_server_result(base, true));
    eth(ETHERNET_EVENT_CONNECTED);
    ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    uint32_t eth_lease = ethernet_link_session();
    lose_ip();
    network_ethernet_promotion_t promotion;
    assert(!network_manager_confirm_ethernet_recovery(base, eth_lease, &promotion));
    assert(default_netif == &prior_default && network_manager_server_online());

    ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    eth_lease = ethernet_link_session();
    arm_promotion_after_setter = true;
    assert(network_manager_confirm_ethernet_recovery(base, eth_lease, &promotion));
    assert(promotion.previous_default == &prior_default && network_manager_generation() == base + 1);
    assert(!arm_promotion_after_setter && !race_at_promotion);
    join_race_job(&promotion_event);
    assert(network_manager_transport() == NETWORK_ETHERNET && !ethernet_link_session());
    assert(!network_manager_server_result(base + 1, true) && !network_manager_server_online());
    network_manager_reject_ethernet_recovery(promotion);
    assert(default_netif == &prior_default && network_manager_state() == NETWORK_RECOVERING);
    assert(ethernet_link_stop() == ESP_OK);
    clean();
    puts("pthread integration: Manager promotion locks real Ethernet state through commit; queued IP loss rejects adoption");
}

static uint32_t assert_epoch_held_while(void (*invalidate)(void))
{
    race_job_t event;
    /* Use the actual Ethernet read just as a promotion does while holding
     * the outer Wi-Fi mux. The host Wi-Fi mutex is distinct from state_lock. */
    test_port_enter(&test_wifi_mux);
    ethernet_link_session_lock();
    uint32_t before = ethernet_link_session_locked();
    assert(before);
    start_race_job(&event, invalidate);
    wait_contended(&event);
    assert(ethernet_link_session_locked() == before);
    ethernet_link_session_unlock();
    test_port_exit(&test_wifi_mux);
    join_race_job(&event);
    assert(!ethernet_link_session());
    return before;
}

static void dropped_dhcp_event(void)
{
    assert(ethernet_link_start() == ESP_OK);
    eth(ETHERNET_EVENT_CONNECTED);
    live_ipv4(0x0a000002);
    assert(!ethernet_link_session()); /* Raw address without DHCP provenance. */
    ethernet_observation_t observation = ethernet_link_observation();
    assert(observation.initialized && observation.link_up && !observation.address_ready && !observation.dhcp_bound);
    test_dhcp_supplied = true;
    live_ipv4(0x0a000002); /* lwIP confirms DHCP, ESP event queue drops GOT_IP. */
    uint32_t lease = ethernet_link_session();
    observation = ethernet_link_observation();
    assert(observation.address_ready && observation.dhcp_bound);
    assert(lease); /* No queued GOT_IP is delivered even on same-IP renewal. */
    live_ipv4(0x0a000002);
    assert(ethernet_link_session() == lease);
    queued_ip(IP_EVENT_ETH_GOT_IP, 0x0a000007); /* Old address from event queue. */
    queued_ip(IP_EVENT_ETH_LOST_IP, 0); /* Delayed loss after the valid lease. */
    assert(ethernet_link_session() == lease);
    test_dhcp_supplied = false;
    live_ipv4(0);
    assert(!ethernet_link_session());
    queued_ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    assert(!ethernet_link_session());
    assert(ethernet_link_stop() == ESP_OK);
    clean();
    observation = ethernet_link_observation();
    assert(!observation.initialized && !observation.address_ready && !observation.link_up);
    puts("PASS DHCP-bound IPv4 callback survives dropped GOT_IP and stale events without reopening an old epoch");
}

static void dhcp_before_application_connected(void)
{
    assert(ethernet_link_start() == ESP_OK);
    /* The SDK glue has already started DHCP, while the application handler
     * has not yet consumed CONNECTED and the GOT_IP post is dropped. */
    test_dhcp_supplied = true;
    live_ipv4(0x0a000002);
    assert(!ethernet_link_session());
    eth(ETHERNET_EVENT_CONNECTED);
    uint32_t lease = ethernet_link_session();
    assert(lease);
    eth(ETHERNET_EVENT_DISCONNECTED);
    assert(!ethernet_link_session());
    test_native_link = false;
    live_ipv4(0x0a000002); /* Old address notification while native link is down. */
    eth(ETHERNET_EVENT_CONNECTED);
    queued_ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    assert(!ethernet_link_session());
    test_native_link = true;
    live_ipv4(0x0a000002);
    assert(ethernet_link_session() > lease);
    test_dhcp_supplied = false;
    assert(ethernet_link_stop() == ESP_OK);
    clean();
    puts("PASS DHCP bind before application CONNECTED, no queued GOT_IP and no stale admission on reconnect");
}

static void wired_lock_races(void)
{
    assert(ethernet_link_start() == ESP_OK);
    eth(ETHERNET_EVENT_CONNECTED);
    ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    uint32_t first = assert_epoch_held_while(lose_link);

    eth(ETHERNET_EVENT_CONNECTED);
    live_ipv4(0);
    queued_ip(IP_EVENT_ETH_GOT_IP, 0x0a000002); /* old queued acquire */
    assert(!ethernet_link_session());
    live_ipv4(0x0a000002);
    queued_ip(IP_EVENT_ETH_LOST_IP, 0); /* earlier loss dispatches before new GOT_IP */
    assert(!ethernet_link_session());
    queued_ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    uint32_t renewed = assert_epoch_held_while(lose_ip);
    assert(renewed > first);

    ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    uint32_t same_ip = assert_epoch_held_while(change_netmask);
    assert(same_ip > renewed);
    queued_ip(IP_EVENT_ETH_GOT_IP, 0x0a000002); /* stale netmask */
    assert(!ethernet_link_session());
    ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    assert(assert_epoch_held_while(change_gateway) > same_ip);
    queued_ip(IP_EVENT_ETH_GOT_IP, 0x0a000002); /* stale gateway */
    assert(!ethernet_link_session());

    /* Publication first: a promotion reading under the same lock sees the
     * invalidation rather than the earlier nonzero epoch. */
    ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    race_job_t before_sample;
    start_race_job(&before_sample, lose_link);
    join_race_job(&before_sample);
    test_port_enter(&test_wifi_mux);
    ethernet_link_session_lock();
    assert(!ethernet_link_session_locked());
    ethernet_link_session_unlock();
    test_port_exit(&test_wifi_mux);
    assert(ethernet_link_stop() == ESP_OK);
    clean();
    puts("pthread driver lock: real event/TCPIP work and promotion epoch sampling serialize");
}

static uint32_t wait_for_fence_post(unsigned expected)
{
    assert(!pthread_mutex_lock(&schedule_lock));
    while (fence_posts < expected) assert(!pthread_cond_wait(&schedule_change, &schedule_lock));
    uint32_t token = posted_fence;
    assert(!pthread_mutex_unlock(&schedule_lock));
    return token;
}

static void wait_for_fence_wait(unsigned expected)
{
    assert(!pthread_mutex_lock(&schedule_lock));
    while (fence_waits < expected) assert(!pthread_cond_wait(&schedule_change, &schedule_lock));
    assert(!pthread_mutex_unlock(&schedule_lock));
}

static void stop_wired(void) { assert(ethernet_link_stop() == ESP_OK); }

static void wired_stop_races(void)
{
    assert(ethernet_link_start() == ESP_OK);
    eth(ETHERNET_EVENT_CONNECTED);
    ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    uint32_t before = ethernet_link_session();
    assert(before);
    ip_event_got_ip_t late = {.esp_netif = netif,
                             .ip_info = {{htonl(0x0a000002)}, {htonl(0xffffff00)}, {htonl(0x0a000001)}}};
    queued_fences = true;
    fence_posts = fence_waits = 0;
    pause_tcpip_callback = true;
    tcpip_callback_paused = false;
    race_job_t callback, stop;
    start_race_job(&callback, lose_ip);

    assert(!pthread_mutex_lock(&schedule_lock));
    while (!tcpip_callback_paused)
        assert(!pthread_cond_wait(&schedule_change, &schedule_lock));
    assert(!pthread_mutex_unlock(&schedule_lock));

    /* Stop invalidates immediately, then waits for TCPIP callback ownership. */
    start_race_job(&stop, stop_wired);
    wait_contended(&stop);
    assert(!ethernet_link_session());
    assert(ext_live && netif && !fence_posts);
    assert(!pthread_mutex_lock(&schedule_lock));
    pause_tcpip_callback = false;
    announce();
    assert(!pthread_mutex_unlock(&schedule_lock));
    join_race_job(&callback);

    uint32_t first = wait_for_fence_post(1);
    wait_for_fence_wait(1);
    assert(!ext_live);
    assert(dispatch(IP_EVENT, IP_EVENT_ETH_GOT_IP, &late));
    assert(!ethernet_link_session());
    uint32_t stale = first - 1;
    assert(dispatch(CAB_ETH_FENCE, 0, &stale));
    wait_for_fence_wait(2);
    assert(fence_posts == 1); /* old token did not advance teardown */
    assert(dispatch(CAB_ETH_FENCE, 0, &first));

    uint32_t final = wait_for_fence_post(2);
    assert(final != first && !netif);
    assert(!dispatch(ETH_EVENT, ETHERNET_EVENT_DISCONNECTED, NULL));
    assert(!dispatch(IP_EVENT, IP_EVENT_ETH_LOST_IP, NULL));
    assert(dispatch(CAB_ETH_FENCE, 0, &final));
    join_race_job(&stop);
    queued_fences = false;
    clean();

    assert(ethernet_link_start() == ESP_OK);
    eth(ETHERNET_EVENT_CONNECTED);
    ip(IP_EVENT_ETH_GOT_IP, 0x0a000002);
    assert(ethernet_link_session() > before);
    assert(ethernet_link_stop() == ESP_OK);
    clean();
    puts("pthread lifecycle: in-flight TCPIP callback, queued late events, exact fence tokens and restart");
}
#endif
int main(void)
{
#if !CONFIG_CAB_ETHERNET_W5500 || !CONFIG_CAB_ETHERNET_HARDWARE_CONFIRMED
    assert(ethernet_link_start()==ESP_ERR_NOT_SUPPORTED);assert(ethernet_link_stop()==ESP_OK);assert(!ethernet_link_has_ip());assert(!ethernet_link_session());assert(!ethernet_link_netif());assert(!calls&&!resources);puts("disabled/gate: zero SDK calls/resources PASS");
#else
    assert(config_ok());assert(!pin_ok(11,true)&&!pin_ok(12,true)&&!pin_ok(19,true)&&!pin_ok(20,true)&&!pin_ok(48,true)&&!pin_ok(0,true)&&!pin_ok(43,true)&&!pin_ok(35,true));
    fail_at=0;assert(ethernet_link_start()==ESP_OK);int steps=step;assert(ethernet_link_start()==ESP_ERR_INVALID_STATE);
    assert(!ethernet_link_session());ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(!ethernet_link_session());
    esp_eth_handle_t foreign_driver=(void*)0x1234;event_handler(NULL,ETH_EVENT,ETHERNET_EVENT_CONNECTED,&foreign_driver);assert(!link_up);
    ip_event_got_ip_t foreign_ip={.esp_netif=(void*)0x1234,.ip_info={.ip={htonl(0x0a000002)}}};event_handler(NULL,IP_EVENT,IP_EVENT_ETH_GOT_IP,&foreign_ip);assert(!ethernet_link_session());
    eth(ETHERNET_EVENT_CONNECTED);assert(!ethernet_link_session());assert(ethernet_link_make_default()!=ESP_OK);
    ip(IP_EVENT_ETH_GOT_IP,0);assert(!ethernet_link_session());ip(IP_EVENT_ETH_GOT_IP,0xe0000001);assert(!ethernet_link_session());
    ip(IP_EVENT_ETH_GOT_IP,0x0a000002);uint32_t a=ethernet_link_session();assert(a);assert(!defaults);char name[6];assert(ethernet_link_get_ifname(name,sizeof name)==ESP_OK&&!strcmp(name,"en0"));
    assert(ethernet_link_make_default()==ESP_OK&&defaults==1);
    ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(ethernet_link_session()==a);
    struct netif foreign_impl={0};ext_live->callback_fn(&foreign_impl,LWIP_NSC_IPV4_ADDRESS_CHANGED,NULL);assert(ethernet_link_session()==a);
    /* No getter during zero -> same-IP recovery; delayed LOST_IP never arrives.
     * A pending GOT_IP must not revive the old epoch or authorize before DHCP. */
    live_ipv4(0);live_ipv4(0x0a000002);assert(!ethernet_link_session());
    queued_ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(ethernet_link_session()>a);a=ethernet_link_session();
    live_ipv4(0);assert(!ethernet_link_has_ip());fake_us+=119000000;
    queued_ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(!ethernet_link_session());
    fake_us+=1000000;assert(!ethernet_link_session()); /* still no delayed event */
    live_ipv4(0x0a000002);assert(!ethernet_link_session());queued_ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(ethernet_link_session()>a);a=ethernet_link_session();
    /* Independent gw/netmask setters lack SETTINGS_CHANGED; both invalidate. */
    netif->impl.gw.addr=htonl(0x0a000004);notify_single_ipv4_field(LWIP_NSC_IPV4_GATEWAY_CHANGED);assert(!ethernet_link_session());
    queued_ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(!ethernet_link_session());live_ipv4(0x0a000002);queued_ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(ethernet_link_session()>a);a=ethernet_link_session();
    netif->impl.netmask.addr=htonl(0xffff0000);notify_single_ipv4_field(LWIP_NSC_IPV4_NETMASK_CHANGED);assert(!ethernet_link_session());live_ipv4(0x0a000002);queued_ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(ethernet_link_session()>a);
    ip(IP_EVENT_ETH_GOT_IP,0x0a000003);uint32_t b=ethernet_link_session();assert(b>a);
    ip(IP_EVENT_ETH_LOST_IP,0);assert(!ethernet_link_has_ip());ip(IP_EVENT_ETH_GOT_IP,0x0a000003);assert(ethernet_link_session()>b);
    eth(ETHERNET_EVENT_DISCONNECTED);assert(!ethernet_link_session());ip(IP_EVENT_ETH_GOT_IP,0x0a000003);assert(!ethernet_link_session());eth(ETHERNET_EVENT_CONNECTED);assert(!ethernet_link_session());ip(IP_EVENT_ETH_GOT_IP,0x0a000003);a=ethernet_link_session();assert(a>b);
    assert(ethernet_link_stop()==ESP_OK);clean();assert(ethernet_link_stop()==ESP_OK);
    assert(ethernet_link_start()==ESP_OK);eth(ETHERNET_EVENT_CONNECTED);ip(IP_EVENT_ETH_GOT_IP,0x0a000003);assert(ethernet_link_session()>a);assert(ethernet_link_stop()==ESP_OK);clean();
    for(int i=1;i<=steps;++i){step=0;fail_at=i;assert(ethernet_link_start()!=ESP_OK);assert(ethernet_link_stop()==ESP_OK);clean();}fail_at=0;
#if CONFIG_CAB_ETHERNET_INT_GPIO >= 0
    isr_borrow=1;int released=reset_releases;assert(ethernet_link_start()==ESP_OK);assert(!isr_owned&&!isr_live);assert(ethernet_link_stop()==ESP_OK);assert(reset_releases>released);clean();isr_borrow=0;
#endif
    same_mac=1;assert(ethernet_link_start()==ESP_ERR_INVALID_STATE);clean();same_mac=0;
    assert(ethernet_link_start()==ESP_OK);remove_callback_fail=1;assert(ethernet_link_stop()==ESP_FAIL);assert(ext_live&&netif_live&&!ethernet_link_session());assert(ethernet_link_start()==ESP_ERR_INVALID_STATE);remove_callback_fail=0;assert(ethernet_link_stop()==ESP_OK);clean();
    assert(ethernet_link_start()==ESP_OK);uninstall_fail=1;assert(ethernet_link_stop()==ESP_FAIL);assert(resources>0&&!ethernet_link_session());assert(ethernet_link_start()==ESP_ERR_INVALID_STATE);uninstall_fail=0;assert(ethernet_link_stop()==ESP_OK);clean();
    assert(ethernet_link_start()==ESP_OK);fence_fail=1;assert(ethernet_link_stop()==ESP_ERR_TIMEOUT);assert(resources>0&&!ethernet_link_session());fence_fail=0;assert(ethernet_link_stop()==ESP_OK);clean();
    assert(ethernet_link_start()==ESP_OK);stop_fail=1;assert(ethernet_link_stop()==ESP_FAIL);stop_fail=0;clean();
    dropped_dhcp_event();
    dhcp_before_application_connected();
    wired_lock_races();
    manager_driver_promotion();
    wired_stop_races();
    assert(ethernet_link_start()==ESP_OK);eth(ETHERNET_EVENT_CONNECTED);generation=UINT32_MAX-1;ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(ethernet_link_session()==UINT32_MAX);ip(IP_EVENT_ETH_GOT_IP,0x0a000003);assert(!ethernet_link_session()&&exhausted);assert(ethernet_link_stop()==ESP_OK);clean();assert(ethernet_link_start()==ESP_ERR_INVALID_STATE);
    printf("real C lifecycle, %d init failure boundaries, cleanup retry, address invalidation, noWrap PASS\n",steps);
#endif
    return 0;
}
