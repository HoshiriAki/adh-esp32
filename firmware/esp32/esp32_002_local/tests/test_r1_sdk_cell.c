/* Actual device r1_link/WSS/ML307 TLS connected to the SDK's real TLS endpoint.
 * Only the existing AT byte-level emulator and target SDK calls are simulated.
 * No ADH command is invoked: the fixture always reports explicit not_sent. */
#include "r1_wss_cell_emulator.h"
#include "r1_link.h"
#include "r1_transport.h"

struct r1_transport { ml307_tls_stream_t *tls; };
static r1_transport_t transport;
static bool cell_ready(void *ctx) { (void)ctx; return true; }
esp_err_t r1_transport_open(network_transport_t route, const char *host, r1_transport_t **out)
{
    assert(route == NETWORK_CELLULAR && !strcmp(host, "localhost"));
    esp_err_t err = ml307_tls_stream_open(host, cell_ready, NULL, &transport.tls);
    if (err == ESP_OK) *out = &transport;
    return err;
}
bool r1_transport_valid(r1_transport_t *s) { return s && ml307_tls_valid(s->tls); }
int r1_transport_read(r1_transport_t *s, void *p, size_t n, int64_t deadline)
{ return ml307_tls_stream_read(s->tls,p,n,deadline); }
int r1_transport_write(r1_transport_t *s,const void *p,size_t n,int64_t deadline)
{ return ml307_tls_stream_write(s->tls,p,n,deadline); }
void r1_transport_close(r1_transport_t *s) { if(s) ml307_tls_close(s->tls); }

static void send_message(r1_link_t *link,const char *type,const char *corr,cJSON *payload,char id[33])
{
    assert(payload && r1_link_send(link,type,corr,payload,id)==ESP_OK);
    cJSON_Delete(payload);
}

int main(int argc,char **argv)
{
    assert(argc==2 && psa_crypto_init()==PSA_SUCCESS);
    port=atoi(argv[1]); assert(port>0 && port<=65535);
    const r1_credentials_t credentials={.origin="https://localhost",.access_key="local-fixture-only-long-wss-key-2026",
      .device="r1-cell-sdk",.site="site-1",.model="YN038",.hardware="rev-a",.boot="11111111111111111111111111111111"};
    const char *event_id="11111111111111111111111111111111-0000000000000001";
    const char *command_id="01234567-89ab-cdef-0123-456789abcdef";
    char event_message[33], result_message[33];
    r1_link_t *link=NULL;
    assert(r1_link_open(NETWORK_CELLULAR,21,&credentials,"",&link)==ESP_OK && link && leased);
    assert(r1_link_activate(link)==ESP_OK);
    cJSON *p=cJSON_CreateObject(); assert(p);
    assert(cJSON_AddStringToObject(p,"eventId",event_id) && cJSON_AddStringToObject(p,"sequence","1") &&
           cJSON_AddNumberToObject(p,"type",7) && cJSON_AddStringToObject(p,"uptimeMs","20") &&
           cJSON_AddStringToObject(p,"payloadHex","7b7d"));
    send_message(link,"EVENT","",p,event_message);
    bool delivered=false, event_acked=false, result_acked=false;
    const int64_t deadline=esp_timer_get_time()+10000000;
    while (esp_timer_get_time()<deadline && !(event_acked && result_acked)) {
        r1_wire_t message={0};
        int recv=r1_link_receive(link,&message);
        assert(recv>=0);
        if (!recv) continue;
        if (!strcmp(message.type,"COMMAND_DELIVERY")) {
            r1_wire_command_t cmd;
            assert(!delivered && r1_wire_command(&message,credentials.site,r1_link_utc_ms(),&cmd));
            assert(!strcmp(cmd.id,command_id) && cmd.row==10 && cmd.column==4);
            p=cJSON_CreateObject(); assert(p && cJSON_AddStringToObject(p,"commandId",cmd.id));
            send_message(link,"COMMAND_RECEIVED",message.id,p,NULL);
            delivered=true;
            p=cJSON_CreateObject(); assert(p && cJSON_AddStringToObject(p,"commandId",cmd.id) &&
                cJSON_AddStringToObject(p,"outcome","not_sent") && cJSON_AddFalseToObject(p,"mechanicalConfirmed"));
            send_message(link,"COMMAND_RESULT","",p,result_message);
        } else if (!strcmp(message.type,"RESULT_ACK")) {
            assert(delivered && !result_acked && !strcmp(message.correlation,result_message));
            assert(!strcmp(r1_wire_string(message.payload,"commandId"),command_id));
            assert(!strcmp(r1_wire_string(message.payload,"outcome"),"not_sent"));
            result_acked=true;
        } else if (!strcmp(message.type,"EVENT_ACK")) {
            assert(!event_acked && !strcmp(message.correlation,event_message));
            assert(!strcmp(r1_wire_string(message.payload,"eventId"),event_id));
            event_acked=true;
        } else assert(!strcmp(message.type,"HEARTBEAT"));
        r1_wire_drop(&message);
    }
    assert(delivered && event_acked && result_acked);
    r1_link_close(&link);
    assert(!link && !leased && released==1);
    puts("R1 full stack: real device auth + SYNC + WSS push + event/result ACK on emulated ML307 PASS");
}
