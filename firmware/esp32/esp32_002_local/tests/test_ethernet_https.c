/* Reuse the unchanged fault-capable SDK boundary fake from the original suite. */
#define main original_regression_main
#define esp_http_client_perform original_perform
#include "test_provision_session_transport.c"
#undef main
#undef esp_http_client_perform
#include "esp_netif.h"
#include "wifi_link.h"
#include "ethernet_link.h"
#include "network_manager.h"
#include "ml307_tls.h"
#include <net/if.h>
#include <sys/socket.h>
#include <netinet/in.h>
esp_err_t esp_http_client_perform(esp_http_client_handle_t);
#include "../main/erp_https.c"
#undef close

static esp_netif_t wifi = {1}, eth = {3};
static bool wifi_up = true, eth_up = true;
static uint32_t wifi_epoch = 7, eth_epoch = 9, generation = 11;
static network_transport_t active = NETWORK_WIFI;
static int expected_interface = 3, dns_fault, dns_calls, socket_closed, interface_seen, tls_bindings;
static int fail_bind, change_on_post, read_mode;
static unsigned char packet[160]; static size_t packet_len;
uint32_t esp_random(void) { return 0xabcd; }
bool wifi_link_has_ip(void) { return wifi_up; }
bool ethernet_link_has_ip(void) { return eth_up; }
uint32_t wifi_link_session(void) { return wifi_epoch; }
uint32_t ethernet_link_session(void) { return eth_epoch; }
esp_netif_t *wifi_link_netif(void) { return &wifi; }
esp_netif_t *ethernet_link_netif(void) { return &eth; }
esp_err_t wifi_link_get_ifname(char *p, size_t n) { assert(n >= 6); strcpy(p,"st1"); return ESP_OK; }
esp_err_t ethernet_link_get_ifname(char *p, size_t n) { assert(n >= 6); strcpy(p,"en3"); return ESP_OK; }
network_transport_t network_manager_transport(void) { return active; }
bool network_manager_is_current(uint32_t g) { return g == generation; }
uint32_t network_manager_generation(void) { return generation; }
uint32_t server_session_generation(void) { return generation; }
bool server_session_ready(void) { return true; }
bool server_session_legacy_mode(void) { return false; }
const char *erp_gateway_origin(void) { return "https://candidate.example"; }
const char *erp_gateway_authorization(void) { return "Bearer test"; }
bool ml307_tls_valid(ml307_tls_stream_t *s) { (void)s; return false; }
void ml307_tls_close(ml307_tls_stream_t *s) { (void)s; }
esp_err_t ml307_tls_open(const char *u,const char *a,const char *o,ml307_tls_stream_t **s,int *status) { (void)u;(void)a;(void)o;(void)s;(void)status;return ESP_FAIL; }
int ml307_tls_read(ml307_tls_stream_t *s,void *b,size_t n) { (void)s;(void)b;(void)n;return -1; }
esp_err_t esp_netif_get_dns_info(esp_netif_t *n,int server,esp_netif_dns_info_t *d)
{
    assert(n->id == expected_interface); ++dns_calls;
    memset(d,0,sizeof *d); d->ip.type = ESP_IPADDR_TYPE_V4;
    if (dns_fault == 7) return ESP_FAIL;
    d->ip.u_addr.ip4.addr = htonl(0xc0000200u + (unsigned)n->id + (unsigned)server*10); return ESP_OK;
}
int fake_socket(int af,int type,int proto) { assert(af == AF_INET && type == SOCK_DGRAM && proto == IPPROTO_UDP); interface_seen=0; return 50; }
int fake_setsockopt(int fd,int level,int key,const void *v,socklen_t n)
{
    assert(fd == 50 && level == SOL_SOCKET);
    if (key == SO_BINDTODEVICE) { assert(n == sizeof(struct ifreq)); assert(!strcmp(((const struct ifreq *)v)->ifr_name,expected_interface == 3 ? "en3" : "st1")); interface_seen=1; if(fail_bind)return -1; }
    else assert(key == SO_RCVTIMEO || key == SO_SNDTIMEO);
    return 0;
}
int fake_connect(int fd,const struct sockaddr *p,socklen_t n)
{
    const struct sockaddr_in *peer=(const struct sockaddr_in *)p;
    assert(fd == 50 && interface_seen && n == sizeof *peer && peer->sin_port == htons(53));
    unsigned a=ntohl(peer->sin_addr.s_addr); assert(a == 0xc0000200u+(unsigned)expected_interface || a == 0xc000020au+(unsigned)expected_interface); return 0;
}
ssize_t fake_send(int fd,const void *b,size_t n,int flags) { assert(fd==50 && !flags && n<=sizeof packet); memcpy(packet,b,n);packet_len=n;return (ssize_t)n; }
ssize_t fake_recv(int fd,void *b,size_t n,int flags)
{
    assert(fd==50 && !flags && n>=packet_len+16); clock_us+=250000;
    if (dns_fault == 1) { errno=EAGAIN;return -1; }
    if (dns_fault == 6) { ++eth_epoch;errno=EAGAIN;return -1; }
    unsigned char *p=b;memcpy(p,packet,packet_len);p[2]=0x81;p[3]=0x80;p[7]=1;
    size_t o=packet_len;unsigned char answer[]={0xc0,0x0c,0,1,0,1,0,0,0,30,0,4,192,0,2,42};memcpy(p+o,answer,sizeof answer);o+=sizeof answer;
    if(dns_fault==2)p[2]|=2; /* truncated: never TCP/global DNS fallback */
    if(dns_fault==3)p[1]^=1; /* mismatched ID: wait, never accept */
    if(dns_fault==4)p[12]^=1; /* question mismatch */
    if(dns_fault==5)p[packet_len+1]=0xff; /* owner compression OOB */
    return (ssize_t)o;
}
int fake_close(int fd) { assert(fd==50);++socket_closed;return 0; }
void esp_transport_ssl_set_interface_name(esp_transport_handle_t t,struct ifreq *i)
{ assert(t->base && !strcmp(i->ifr_name,expected_interface==3?"en3":"st1"));++tls_bindings; }
esp_err_t esp_http_client_perform(esp_http_client_handle_t c)
{ if(change_on_post) { ++eth_epoch; } return original_perform(c); }
esp_err_t esp_http_client_set_url(esp_http_client_handle_t c,const char *path)
{ assert(c && path[0]=='/' && path[1]!='/');return ESP_OK; }
esp_err_t esp_http_client_close(esp_http_client_handle_t c) { (void)c;return ESP_OK; }
esp_err_t esp_http_client_open(esp_http_client_handle_t c,int n)
{ assert(n==0);return esp_transport_connect(c->config.transport,"192.0.2.42",443,8000) < 0 ? ESP_FAIL : ESP_OK; }
int esp_http_client_fetch_headers(esp_http_client_handle_t c) { (void)c;return 4; }
int esp_http_client_read(esp_http_client_handle_t c,char *b,int n)
{
    if(read_mode==1)return 0;
    if(read_mode==2){++generation;return 1;}
    if(read_mode==3){++eth_epoch;return 1;}
    if(read_mode==4){int r;do { r=esp_transport_read(c->config.transport,b,n,8000); } while(r>=0);return r;}
    return 0;
}
int main(void)
{
    char response[8]; int status; https_diagnostics_t diag;
    mode=0;
    /* Ethernet candidate while Wi-Fi is active: separate interface and DNS. */
    assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_OK);
    assert(active==NETWORK_WIFI && status==200 && tls_bindings==1 && socket_closed==1);
    active=NETWORK_ETHERNET; expected_interface=1;
    assert(https_post_wifi("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_OK);
    assert(https_post_diagnosed("https://candidate.example/path","{}",NULL,response,sizeof response,&status,&diag)==ESP_OK && diag.connected);
    assert(https_dns_probe("candidate.example",5000)==ESP_OK); /* Wi-Fi even under ETH default */
    expected_interface=3;
    assert(https_post("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_OK);
    /* Active authenticated same-origin calls reuse one client until epoch change or failure.
     * A failed transaction is reported once: rebuilding belongs to the NEXT request. */
    int initial_dns=dns_calls;
    assert(https_post("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
    assert(https_post("https://candidate.example/path-next","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
    assert(dns_calls==initial_dns+1);
    ++generation;
    assert(https_post("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
    assert(dns_calls==initial_dns+2);
    mode=2;
    assert(https_post("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status)!=ESP_OK);
    assert(dns_calls==initial_dns+2);
    mode=0;
    assert(https_post("https://candidate.example/path","{}","Bearer test",response,sizeof response,&status)==ESP_OK);
    assert(dns_calls==initial_dns+3);
    https_release_idle_connection();
    for(dns_fault=1;dns_fault<=7;dns_fault++) {
        clock_us=0;int before=tls_bindings;
        assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)!=ESP_OK);
        assert(before==tls_bindings && active==NETWORK_ETHERNET && clock_us<=5000000);
    }
    dns_fault=0;fail_bind=1;
    assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)!=ESP_OK);fail_bind=0;
    eth_up=false;int before=dns_calls;
    assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_ERR_INVALID_STATE && before==dns_calls);eth_up=true;
    change_on_post=1;
    assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_ERR_INVALID_STATE);change_on_post=0;
    /* All existing continuous I/O deadline cases remain bounded when bound. */
    for(mode=9;mode<=16;mode++) { clock_us=0;assert(https_post_ethernet("https://candidate.example/path","{}",NULL,response,sizeof response,&status)==ESP_ERR_TIMEOUT);assert(clock_us<=20260000); }
    mode=0;
    ota_transport_t t=https_ota_transport();char b[8];
    for(read_mode=0;read_mode<=4;read_mode++) {
        clock_us=0;void *s=NULL;
        assert(t.open(NULL,"https://candidate.example/path",&s)==ESP_OK && s && t.valid(s));
        if(read_mode==1)mode=6; /* EOF without complete content is not success */
        int got=t.read(s,b,sizeof b);
        assert(read_mode==0 ? got==0 : got<0);
        if(read_mode==4)assert(clock_us<=2250000); /* DNS .25s + read <=1.5s + native CPU/step */
        mode=0;t.close(s);
    }
    void *s=NULL;clock_us=0;read_mode=0;assert(t.open(NULL,"https://candidate.example/path",&s)==ESP_OK);
    clock_us=900000000;assert(!t.valid(s) && t.read(s,b,sizeof b)<0);t.close(s);
    /* Wi-Fi OTA uses the same selected binding, never an Ethernet default. */
    active=NETWORK_WIFI;expected_interface=1;clock_us=0;
    assert(t.open(NULL,"https://candidate.example/path",&s)==ESP_OK && t.valid(s));t.close(s);
    /* Positive compressed CNAME chain and loop rejection in the real parser. */
    unsigned char question[]={0xab,0xcd,1,0,0,1,0,0,0,0,0,0,1,'a',0,0,1,0,1};
    unsigned char answer[64];memcpy(answer,question,sizeof question);answer[2]=0x81;answer[3]=0x80;answer[7]=2;
    unsigned char records[]={0xc0,12,0,5,0,1,0,0,0,1,0,3,1,'b',0,0xc0,31,0,1,0,1,0,0,0,1,0,4,192,0,2,42};
    memcpy(answer+sizeof question,records,sizeof records);char resolved[48];
    assert(native_dns_answer(answer,sizeof question+sizeof records,question,sizeof question,resolved)==ESP_OK && !strcmp(resolved,"192.0.2.42"));
    answer[31]=0xc0;answer[32]=31;
    assert(native_dns_answer(answer,sizeof question+sizeof records,question,sizeof question,resolved)!=ESP_OK);
    /* Malformed DNS compression fuzz under ASan/UBSan; bounded loops only. */
    unsigned char q[32]={0},p[512];char address[48];q[5]=1;q[12]=1;q[13]='a';q[15]=0;q[16]=1;q[18]=1;
    for(unsigned i=0;i<4096;i++){
        for(unsigned j=0;j<sizeof p;j++)p[j]=(unsigned char)(i*31+j*17);
        memcpy(p,q,19);p[2]=0x81;p[3]=0x80;p[7]=(unsigned char)(i%18);
        (void)native_dns_answer(p,i%513,q,19,address);
    }
    puts("native HTTPS production C ASan/UBSan PASS: selected DNS server + UDP/TLS interface, original hostname/Host/CA, candidate isolation, TC/ID/question/owner/timeouts/no fallback, epoch invalidation, decorator 20s, Ethernet OTA generation/epoch/short EOF/15min/1.5s read");
    return 0;
}
