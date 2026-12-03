/* Actual production PDP query/parser over one-byte fragmented fake UART.
 * No device and no PDP configuration commands. */
#include "ml307_at.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
_Static_assert(ML307_UART_NUMBER == 2, "UART2 required");
_Static_assert(ML307_UART_RX_GPIO == 11 && ML307_UART_TX_GPIO == 12, "wiring changed");
_Static_assert(ML307_UART_DEFAULT_BAUD == 115200, "baud default changed");
typedef struct {
    const char *activation, *addresses, *rx;
    char command[128];
    size_t used;
    int64_t now;
    unsigned commands, lines;
} fake_t;
static int tx(void *ctx,const void *bytes,size_t n)
{
    fake_t *f=ctx; assert(f->used+n<sizeof f->command);
    memcpy(f->command+f->used,bytes,n); f->used+=n; f->command[f->used]=0;
    if (f->used>=2 && !strcmp(f->command+f->used-2,"\r\n")) {
        /* Exact allowlist: catches every forbidden activation/APN/CID write. */
        if (!strcmp(f->command,"AT+CGACT?\r\n")) f->rx=f->activation;
        else { assert(!strcmp(f->command,"AT+CGPADDR\r\n")); f->rx=f->addresses; }
        f->commands++; f->used=0;
    }
    return (int)n;
}
static int rx(void *ctx,void *bytes,size_t n,unsigned ms)
{
    fake_t *f=ctx; (void)n;
    if (f->rx && *f->rx) {*(char*)bytes=*f->rx++; f->now++; return 1;}
    f->now+=ms; return 0;
}
static int64_t now(void *ctx) {return ((fake_t*)ctx)->now;}
static void line(void *ctx,const char *text) { fake_t *f=ctx; f->lines++; (void)text; }
static ml307_status_t query(const char *act,const char *addr,ml307_pdp_state_t expected)
{
    fake_t f={.activation=act,.addresses=addr};
    ml307_socket_io_t io={.ctx=&f,.write=tx,.read=rx,.now=now,.line=line};
    ml307_socket_t socket; ml307_socket_init(&socket,&io);
    /* A previous successful result must not survive an unknown/error refresh. */
    ml307_status_t s={.sim_ready=true,.registered=true,.attached=true,.pdp_state=ML307_PDP_READY,.active_cid=1};
    strcpy(s.ipv4,"192.0.2.99");
    esp_err_t e=ml307_at_query_pdp(&socket,&s);
    assert(s.pdp_state==expected);
    assert((e==ESP_OK)==(expected!=ML307_PDP_UNKNOWN));
    assert(ml307_at_status_eligible(&s)==(expected==ML307_PDP_READY));
    assert(socket.io.ctx==&f && socket.io.line==line && f.lines>0); /* callback restored/forwarded */
    if (expected==ML307_PDP_UNKNOWN) assert(s.pdp_error[0] && !s.ipv4[0] && !s.ipv6[0]);
    else assert(!s.pdp_error[0] && f.commands==2);
    s.attached=false; assert(!ml307_at_status_eligible(&s)); s.attached=true;
    s.sim_ready=false; assert(!ml307_at_status_eligible(&s)); s.sim_ready=true;
    s.registered=false; assert(!ml307_at_status_eligible(&s)); s.registered=true;
    return s;
}
int main(void)
{
    ml307_status_t s=query("+CGACT: 1,0\r\n+CEREG: 1\r\n+CGACT: 9,1\r\n+CGACT: 15,1\r\nOK\r\n",
        "+CGPADDR: 15,\"2001:db8::15\"\r\n+CGPADDR: 1,\"192.0.2.1\"\r\n+CGPADDR: 9,\"10.2.3.4\",\"2409:8D80:6021:A18::1\"\r\nOK\r\n",ML307_PDP_READY);
    assert(s.pdp_context_count==3 && s.active_cid==9 && !strcmp(s.ipv4,"10.2.3.4") && !strcmp(s.ipv6,"2409:8D80:6021:A18::1"));
    assert(s.pdp_contexts[2].cid==15 && !strcmp(s.pdp_contexts[2].ipv6,"2001:db8::15"));
    s=query("+CGACT: 0,1\r\nOK\r\n","+CGPADDR: 0,\"10.89.2.181\"\r\nOK\r\n",ML307_PDP_READY); assert(s.active_cid==0);
    s=query("+CGACT: 7,1\r\nOK\r\n","+CGPADDR: 7,\"2001:0db8:0000:0000:0000:0000:0000:0007\"\r\nOK\r\n",ML307_PDP_READY); assert(s.active_cid==7 && !s.ipv4[0]);
    query("+CGACT: 1,0\r\n+CGACT: 3,0\r\nOK\r\n","+CGPADDR: 1\r\n+CGPADDR: 3,\"10.1.2.3\"\r\nOK\r\n",ML307_PDP_INACTIVE);
    const char *empty[]={"+CGPADDR: 9\r\nOK\r\n","+CGPADDR: 9,\"\"\r\nOK\r\n","+CGPADDR: 9,\"0.0.0.0\",\"::\"\r\nOK\r\n","+CGPADDR: 9,\"127.0.0.1\",\"fe80::1\"\r\nOK\r\n"};
    for(unsigned i=0;i<sizeof empty/sizeof empty[0];i++) query("+CGACT: 9,1\r\nOK\r\n",empty[i],ML307_PDP_ACTIVE_WITHOUT_ADDRESS);
    const char *badact[]={"OK\r\n","ERROR\r\n","+CME ERROR: 30\r\n","+CGACT: 9,2\r\nOK\r\n","+CGACT: -1,1\r\nOK\r\n","+CGACT: 16,1\r\nOK\r\n","+CGACT: 9,1junk\r\nOK\r\n","+CGACT: 9,1\r\n+CGACT: 9,0\r\nOK\r\n","+CGACT: 9,1\r\n","+CGACT: 9,1\r\n+CGPADDR: 9,\"10.1.2.3\"\r\nOK\r\n"};
    for(unsigned i=0;i<sizeof badact/sizeof badact[0];i++) query(badact[i],"OK\r\n",ML307_PDP_UNKNOWN);
    const char *badaddr[]={"ERROR\r\n","+CME ERROR: 148\r\n","OK\r\n","+CGPADDR: 8,\"10.1.2.3\"\r\nOK\r\n","+CGPADDR: 9,10.1.2.3\r\nOK\r\n","+CGPADDR: 9,\"256.1.2.3\"\r\nOK\r\n","+CGPADDR: 9,\"2001:::1\"\r\nOK\r\n","+CGPADDR: 9,\"10.1.2.3\"junk\r\nOK\r\n","+CGPADDR: 9,\"10.1.2.3\"\r\n+CGPADDR: 9,\"10.1.2.3\"\r\nOK\r\n","+CGPADDR: 9,\"10.1.2.3\",\"10.1.2.4\"\r\nOK\r\n","+CGPADDR: 9,\"10.1.2.3\"\r\n","+CGPADDR: 9,\"10.1.2.3"};
    for(unsigned i=0;i<sizeof badaddr/sizeof badaddr[0];i++) query("+CGACT: 9,1\r\nOK\r\n",badaddr[i],ML307_PDP_UNKNOWN);
    /* A good CID does not hide another active CID's missing/bad readback. */
    query("+CGACT: 9,1\r\n+CGACT: 15,1\r\nOK\r\n","+CGPADDR: 9,\"10.1.2.3\"\r\nOK\r\n",ML307_PDP_UNKNOWN);
    s=query("+CGACT: 9,1\r\nOK\r\n","+CME ERROR: 148\r\n",ML307_PDP_UNKNOWN); assert(!strcmp(s.pdp_error,"+CME ERROR: 148"));
    assert(ml307_at_query_pdp(NULL,&s)==ESP_ERR_INVALID_ARG);
    assert(!ml307_at_status_eligible(NULL));
    puts("ML307 production PDP query: multi-CID/CID0, IPv4/IPv6, inactive/no-address, malformed/incomplete/error/timeout fail closed; UART2 RX11 TX12; read-only allowlist PASS");
}
