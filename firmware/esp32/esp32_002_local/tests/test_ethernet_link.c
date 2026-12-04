/* Compile the production implementation, not a reimplemented state machine. */
#include <assert.h>
#include <stdio.h>
#include "fake_sdk.h"
#include "../main/ethernet_link.c"
const char *ETH_EVENT = "eth", *IP_EVENT = "ip";
static int resources, step, fail_at, calls, defaults, same_mac, stop_fail, uninstall_fail, fence_fail;
static int bus_live, isr_live, handlers_live, netif_live, isr_borrow, reset_releases;
static int in_tcpip, remove_callback_fail;
static int64_t fake_us;
static netif_ext_callback_t *ext_live;
static bool fail(void) { ++calls; return ++step == fail_at; }
static void *allocate(size_t n) { if (fail()) return NULL; ++resources; return calloc(1,n); }
static void release(void *p) { assert(p); --resources; free(p); }
EventGroupHandle_t xEventGroupCreate(void) { return allocate(1); }
void vEventGroupDelete(EventGroupHandle_t p) { release(p); }
unsigned xEventGroupSetBits(EventGroupHandle_t p,unsigned b) { assert(p); return b; }
unsigned xEventGroupClearBits(EventGroupHandle_t p,unsigned b) { assert(p); return b; }
unsigned xEventGroupWaitBits(EventGroupHandle_t p,unsigned b,int a,int c,unsigned d) { (void)a;(void)c;(void)d;assert(p);return b; }
typedef struct { esp_event_base_t base; fake_handler_t cb; void *arg; } registration_t;
static registration_t *fence_reg;
esp_err_t esp_event_handler_instance_register(esp_event_base_t b,int id,fake_handler_t f,void *a,void **out)
{ (void)id; registration_t *r=allocate(sizeof *r); if(!r)return ESP_FAIL; *r=(registration_t){b,f,a};*out=r; ++handlers_live; if(b!=ETH_EVENT && b!=IP_EVENT)fence_reg=r;return ESP_OK; }
esp_err_t esp_event_handler_instance_unregister(esp_event_base_t b,int i,void *p)
{ (void)b;(void)i;if(p==fence_reg)fence_reg=NULL; --handlers_live;release(p);return ESP_OK; }
esp_err_t esp_event_post(esp_event_base_t b,int id,const void *p,size_t n,unsigned t)
{ (void)n;(void)t;if(fence_fail)return ESP_ERR_TIMEOUT; assert(fence_reg);fence_reg->cb(fence_reg->arg,b,id,(void*)p);return ESP_OK; }
int64_t esp_timer_get_time(void) { fake_us+=100000;return fake_us; }
esp_err_t esp_netif_tcpip_exec(esp_netif_callback_fn fn,void *ctx) {
    if(ext_live ? remove_callback_fail : fail()) return ESP_FAIL;
    assert(!in_tcpip);in_tcpip=1;esp_err_t e=fn(ctx);in_tcpip=0;return e;
}
void *esp_netif_get_netif_impl(esp_netif_t *n) {assert(in_tcpip&&n);return fail()?NULL:&n->impl;}
void netif_add_ext_callback(netif_ext_callback_t *c,netif_ext_callback_fn fn) {assert(in_tcpip&&!ext_live);c->callback_fn=fn;ext_live=c;++resources;}
void netif_remove_ext_callback(netif_ext_callback_t *c) {assert(in_tcpip&&ext_live==c);ext_live=NULL;--resources;}

esp_netif_t *esp_netif_new(const esp_netif_config_t *c) { assert(c->base->route_prio<10);esp_netif_t *p=allocate(sizeof *p);if(p)++netif_live;return p; }
void esp_netif_destroy(esp_netif_t *p) { assert(!ext_live&&!in_tcpip);--netif_live;release(p); }
esp_err_t esp_netif_attach(esp_netif_t *n,void *g) {assert(n&&g);return fail()?ESP_FAIL:ESP_OK;}
void esp_netif_action_stop(void *n,esp_event_base_t b,int32_t id,void *p) { (void)b;(void)id;(void)p;assert(n); }
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t *n,char *p) {assert(n);strcpy(p,"en0");return ESP_OK;}
esp_err_t esp_netif_set_default_netif(esp_netif_t *n) {assert(n);++defaults;return ESP_OK;}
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
static void live_ipv4(uint32_t v) {
    struct netif *n=&netif->impl;
    netif_nsc_reason_t reason=0;
    if(n->ip.addr!=htonl(v))reason|=LWIP_NSC_IPV4_ADDRESS_CHANGED;
    if(n->netmask.addr!=htonl(0xffffff00))reason|=LWIP_NSC_IPV4_NETMASK_CHANGED;
    if(n->gw.addr!=htonl(0x0a000001))reason|=LWIP_NSC_IPV4_GATEWAY_CHANGED;
    n->ip.addr=htonl(v);n->netmask.addr=htonl(0xffffff00);n->gw.addr=htonl(0x0a000001);
    if(reason)reason|=LWIP_NSC_IPV4_SETTINGS_CHANGED;
    if(v)reason|=LWIP_NSC_IPV4_ADDR_VALID;
    assert(ext_live&&!in_tcpip);in_tcpip=1;ext_live->callback_fn(n,reason,NULL);in_tcpip=0;
}
static void ip(int id,uint32_t v) {live_ipv4(v);queued_ip(id,v);}
static void clean(void) { assert(!resources&&!bus_live&&!isr_live&&!handlers_live&&!netif_live);assert(!ethernet_link_session()); }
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
    netif->impl.gw.addr=htonl(0x0a000004);ext_live->callback_fn(&netif->impl,LWIP_NSC_IPV4_GATEWAY_CHANGED,NULL);assert(!ethernet_link_session());
    queued_ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(!ethernet_link_session());live_ipv4(0x0a000002);queued_ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(ethernet_link_session()>a);a=ethernet_link_session();
    netif->impl.netmask.addr=htonl(0xffff0000);ext_live->callback_fn(&netif->impl,LWIP_NSC_IPV4_NETMASK_CHANGED,NULL);assert(!ethernet_link_session());live_ipv4(0x0a000002);queued_ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(ethernet_link_session()>a);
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
    assert(ethernet_link_start()==ESP_OK);eth(ETHERNET_EVENT_CONNECTED);generation=UINT32_MAX-1;ip(IP_EVENT_ETH_GOT_IP,0x0a000002);assert(ethernet_link_session()==UINT32_MAX);ip(IP_EVENT_ETH_GOT_IP,0x0a000003);assert(!ethernet_link_session()&&exhausted);assert(ethernet_link_stop()==ESP_OK);clean();assert(ethernet_link_start()==ESP_ERR_INVALID_STATE);
    printf("real C lifecycle, %d init failure boundaries, cleanup retry, address invalidation, noWrap PASS\n",steps);
#endif
    return 0;
}
