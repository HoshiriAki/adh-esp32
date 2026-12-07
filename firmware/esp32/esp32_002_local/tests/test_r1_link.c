#include "r1_link.h"
#include "runtime_random.h"
#include "mbedtls/md.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct r1_wss { unsigned step; bool active; char next[4097]; size_t n; };
static struct r1_wss *current;
static const char sid[]="22222222222222222222222222222222";
static const char nonce[]="33333333333333333333333333333333";
static const char key[]="test-fixture-distinct-full-length-key";
static r1_credentials_t cred={.device="test-device",.site="site1",.model="E100",.hardware="YN038-1.1",
    .access_key=key,.origin="https://unit.invalid",.boot="11111111111111111111111111111111"};
static uint32_t generation=13;
static unsigned random_counter, handshakes, closes, fault;
static int64_t monotonic=1;

int64_t esp_timer_get_time(void) { monotonic+=1000; return monotonic; }
esp_err_t runtime_random_fill(void *out,size_t n) {memset(out,++random_counter,n);return ESP_OK;}
esp_err_t r1_wss_connect(network_transport_t route,const char *origin,r1_wss_t **out)
{
    assert(route==NETWORK_WIFI && !strcmp(origin,cred.origin) && !current);
    *out=current=calloc(1,sizeof *current); assert(current); return ESP_OK;
}
void r1_wss_close(r1_wss_t *s) { assert(s==current); current=NULL; free(s); ++closes; }
int r1_wss_receive(r1_wss_t *s,char *body,size_t n)
{
    assert(s==current && n>=4097);
    if (!s->n) return 0;
    int result=(int)s->n;
    memcpy(body,s->next,s->n); s->n=0; return result;
}
static void reply(r1_wss_t *s,const char *type,const char *corr,uint32_t g,const char *field,const char *value)
{
    r1_wire_identity_t i={cred.device,cred.boot,g,sid};
    cJSON *p=cJSON_CreateObject();assert(p);
    if (field) assert(cJSON_AddStringToObject(p,field,value));
    int64_t now=r1_link_utc_ms();
    s->n=r1_wire_encode(s->next,sizeof s->next,&i,type,"44444444444444444444444444444444",corr,now,now+30000,p);
    assert(s->n);cJSON_Delete(p);
}
esp_err_t r1_wss_send(r1_wss_t *s,const char *body,size_t n)
{
    assert(s==current && n<=4096);
    r1_wire_t m;
    assert(r1_wire_decode(body,n,r1_link_utc_ms(),&m));
    assert(m.identity.generation==generation);
    if (!s->step) {
        assert(!strcmp(m.type,"HELLO") && !m.identity.session[0]);
        assert(!strcmp(r1_wire_string(m.payload,"siteId"),cred.site));
        reply(s,"CHALLENGE",m.id,generation+(fault==1),"serverNonce",nonce);
    } else if (s->step==1) {
        assert(!strcmp(m.type,"AUTH_PROOF") && !strcmp(m.identity.session,sid));
        char line[300], client[33], wanted[65];
        for (unsigned i=0;i<16;i++) snprintf(client+i*2,3,"%02x",(random_counter-2)&255);
        snprintf(line,sizeof line,"adh-wss-v2\n%s\n%s\n%s\n%lu\n%s\n%s\n%s\n",cred.device,cred.site,cred.boot,
                 (unsigned long)generation,sid,client,nonce);
        uint8_t out[32];
        /* The transcript is constructed independently of the device helper. */
        assert(mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),(const unsigned char *)key,strlen(key),
                             (const unsigned char *)line,strlen(line),out)==0);
        for(unsigned j=0;j<32;j++)snprintf(wanted+j*2,3,"%02x",out[j]);
        assert(!strcmp(wanted,r1_wire_string(m.payload,"mac")));
        reply(s,"SESSION_ESTABLISHED",m.id,generation,NULL,NULL);
    } else if (s->step==2) {
        assert(!strcmp(m.type,"SYNC"));
        assert(!strcmp(r1_wire_string(m.payload,"pendingCommandId"),""));
        reply(s,"SYNC_RESULT",fault==2 ? "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa":m.id,generation,NULL,NULL);
    } else {
        assert(!strcmp(m.type,"READY") || !strcmp(m.type,"HEARTBEAT"));
        if (!strcmp(m.type,"READY")) { assert(!s->active); s->active=true; ++handshakes; }
    }
    ++s->step;
    r1_wire_drop(&m);
    return ESP_OK;
}

int main(void)
{
    r1_link_t *link=NULL;
    for (fault=1;fault<=2;fault++) {
        assert(r1_link_open(NETWORK_WIFI,generation,&cred,"",&link)!=ESP_OK);
        assert(!link && !current);
    }
    fault=0;
    assert(r1_link_open(NETWORK_WIFI,generation,&cred,"",&link)==ESP_OK && link);
    assert(!current->active && !handshakes);
    assert(r1_link_activate(link)==ESP_OK && handshakes==1);
    assert(r1_link_activate(link)==ESP_ERR_INVALID_STATE);
    r1_wire_t parsed;
    reply(current,"HEARTBEAT","",generation,NULL,NULL);
    assert(r1_link_receive(link,&parsed)==1 && !strcmp(parsed.type,"HEARTBEAT"));r1_wire_drop(&parsed);
    reply(current,"HEARTBEAT","",generation+1,NULL,NULL);
    assert(r1_link_receive(link,&parsed)==-1);
    r1_link_close(&link);
    assert(closes==3);
    for (unsigned i=0;i<75;i++) {
        ++generation;
        assert(r1_link_open(NETWORK_WIFI,generation,&cred,"",&link)==ESP_OK);
        assert(r1_link_activate(link)==ESP_OK);
        monotonic+=46000000;
        assert(r1_link_receive(link,&parsed)==-1); /* Half-open liveness fence. */
        r1_link_close(&link);
    }
    assert(handshakes==76 && !current);
    puts("R1 device session: proof transcript, challenge/SYNC correlation, no early READY, stale generation, 75 reconnects");
    return 0;
}
