#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "cJSON.h"
#include "network_manager.h"
#include "server_session.h"
#include "erp_gateway.h"
#include "ml307_at.h"
#include "event_journal.h"
#include "esp_app_desc.h"
const esp_app_desc_t *esp_app_get_description(void) { static esp_app_desc_t d={.version="host-test-v1"};return &d; }
#include "telemetry.h"
#include "adh_local.h"
#include "ota_service.h"
void ota_service_status(ota_service_status_t *s) {memset(s,0,sizeof *s);s->phase="disabled";s->last_result=ESP_ERR_INVALID_STATE;}
int esp_reset_reason(void) { return 1; }
unsigned esp_get_free_heap_size(void) {return 123456;}
void adh_local_status(adh_local_status_t *s) {memset(s,0,sizeof *s);s->fw_version=0x102;s->model_code=0x100;s->capability=4;}
void adh_local_operation_status(adh_local_operation_status_t *s) {memset(s,0,sizeof *s);s->available=true;s->row=2;s->column=3;s->result=ADH_OPEN_UNKNOWN;s->uptime_ms=123;s->unknown_count=7;s->fc10_ack_count=UINT32_MAX;
    s->refusal_ms=UINT64_MAX;s->refusal_reason="fc10_exchange_uncertain";
    strcpy(s->refusal_id,"00000000-0000-4000-8000-000000000042");}
static ml307_pdp_state_t snapshot_pdp_state;
static unsigned snapshot_cid=7;
void ml307_at_status(ml307_status_t *s) {memset(s,0,sizeof *s);s->state=ML307_REGISTERING;s->rssi=10;s->pdp_state=snapshot_pdp_state;s->pdp_context_count=3;s->active_cid=snapshot_cid;strcpy(s->ipv4,"10.23.45.67");strcpy(s->ipv6,"2001:db8:1234:5678:9abc:def0:1234:5678");}
bool wifi_link_rssi(int *rssi) { *rssi=-65;return true; }
static bool event_wrong_ack;
static unsigned event_deletes;
esp_err_t event_journal_get_stats(event_journal_stats_t *s) { memset(s,0,sizeof *s);s->durable_count=1;return ESP_OK; }
esp_err_t event_journal_peek(event_journal_record_t *r) {memset(r,0,sizeof *r);strcpy(r->id,"0123456789abcdef0123456789abcdef-0000000000000001");r->sequence=1;r->type=4;r->payload_len=3;r->payload[0]=0;r->payload[1]=0xff;r->payload[2]=0x0a;return ESP_OK;}
esp_err_t event_journal_ack(const char *id) {assert(!strcmp(id,"0123456789abcdef0123456789abcdef-0000000000000001"));++event_deletes;return ESP_OK;}

static int64_t now_us=1000;
static uint32_t wifi=1;
static uint8_t protocol=1;
static bool fail_wifi, change_during_post, bad_ack;
static unsigned wifi_calls, cell_calls;
static unsigned corrupt_nonce, corrupt_request, lease_ms=10000;
int64_t esp_timer_get_time(void) { return now_us; }
uint32_t wifi_link_session(void) { return wifi; }
#ifndef WIFI_LINK_REAL_TEST
void wifi_link_session_lock(void) {}
void wifi_link_session_unlock(void) {}
uint32_t wifi_link_session_locked(void) { return wifi; }
#endif
void esp_fill_random(void *p, size_t n) { static unsigned seed; memset(p, ++seed, n); }
static bool fail_rng;
esp_err_t runtime_random_fill(void *p,size_t n) {if(fail_rng)return ESP_FAIL;esp_fill_random(p,n);return ESP_OK;}
esp_err_t event_journal_submit(uint16_t t,const void *p,size_t n,uint64_t u) { (void)t;(void)p;(void)n;(void)u;return ESP_OK; }
esp_err_t config_store_get_u8(const char *ns,const char *k,uint8_t *out) { (void)ns;assert(!strcmp(k,"protocol"));*out=protocol;return ESP_OK; }
esp_err_t config_store_get_str(const char *ns,const char *k,char *out,size_t *n)
{
    (void)ns; const char *v = !strcmp(k,"base_url") ? "https://example.com" : !strcmp(k,"site_id") ? "site-1" :
        !strcmp(k,"token") ? "secret" : !strcmp(k,"device_id") ? "device-1" : !strcmp(k,"model") ? "yn038" : "rev-a";
    assert(*n > strlen(v)); strcpy(out,v); *n=strlen(v)+1; return ESP_OK;
}
static void ack_body(const char *json,char *response,size_t cap)
{
    cJSON *body=cJSON_Parse(json), *ack=cJSON_CreateObject();
    assert(body && ack);
    const char *type=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(body,"type"));
    cJSON_AddNumberToObject(ack,"version",1);
    cJSON_AddStringToObject(ack,"type",!strcmp(type,"DEVICE_HELLO") ? "SERVER_HELLO_ACK" : "SERVER_REPORT_ACK");
    static bool exported_ready;
    const char *export_path=getenv("R16_TEST_READY_JSON");
    if(cJSON_GetObjectItemCaseSensitive(body,"status") && !exported_ready && export_path) {
        FILE *f=fopen(export_path,"w");assert(f);fputs(json,f);fclose(f);exported_ready=true;
    }
    cJSON_AddItemToObject(ack,"deviceId",cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(body,"deviceId"),1));
    cJSON_AddItemToObject(ack,"bootId",cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(body,"bootId"),1));
    cJSON_AddItemToObject(ack,"generation",cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(body,"generation"),1));
    cJSON_AddItemToObject(ack,"requestId",corrupt_request ? cJSON_CreateString("wrong-request") : cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(body,"requestId"),1));
    cJSON_AddItemToObject(ack,"sessionNonce",corrupt_nonce ? cJSON_CreateString("wrong-nonce") : cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(body,"sessionNonce"),1));
    cJSON_AddStringToObject(ack,"sessionId","server-session");
    cJSON_AddNumberToObject(ack,"leaseMs",lease_ms);
    if (bad_ack) cJSON_AddStringToObject(ack,"deviceId","duplicate");
    char *text=cJSON_PrintUnformatted(ack); assert(strlen(text)<cap);strcpy(response,text);free(text);cJSON_Delete(body);cJSON_Delete(ack);
}
esp_err_t https_post(const char *url,const char *json,const char *auth,char *response,size_t cap,int *status)
{
    ++wifi_calls;assert(!strcmp(auth,"Bearer secret"));*status=200;
    if (fail_wifi) return ESP_ERR_TIMEOUT;
    if (change_during_post) { wifi=0;network_manager_invalidate(); }
    if (strstr(url,"/session/")) ack_body(json,response,cap);
    else if (strstr(url,"/events")) {
        cJSON *b=cJSON_Parse(json);assert(b);
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b,"payload")),"00ff0a"));
        snprintf(response,cap,"{\"version\":1,\"type\":\"EVENT_ACK\",\"generation\":%lu,\"sessionId\":\"%s\",\"id\":\"%s\"}",
            (unsigned long)cJSON_GetObjectItemCaseSensitive(b,"generation")->valuedouble,
            cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b,"sessionId")),event_wrong_ack?"wrong-id":cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(b,"id")));
        cJSON_Delete(b);
    }
    else if (strstr(url,"/poll")) {
        time_t expiry=time(NULL)+10;struct tm tm;gmtime_r(&expiry,&tm);char utc[32];strftime(utc,sizeof utc,"%Y-%m-%dT%H:%M:%S.000Z",&tm);
        snprintf(response,cap,"{\"command\":{\"id\":\"01234567-89ab-cdef-0123-456789abcdef\",\"siteId\":\"site-1\",\"mappingVersion\":\"E100\",\"holdMs\":200,\"row\":1,\"column\":1,\"expiresAt\":\"%s\"}}",utc);
    } else strcpy(response,"{}");
    return ESP_OK;
}
static void set_cell_up(bool ready) { network_manager_publish_cellular(ready); }
static void advance_cell_time(int64_t interval)
{
    /* A live modem normally probes every 15 seconds. Keep these scheduler
     * tests about retry clocks, independent of the separately tested expiry. */
    while (interval >= 15000000) {
        now_us += 15000000;
        interval -= 15000000;
        set_cell_up(true);
    }
    now_us += interval;
}
static esp_err_t cell_post(const char *u,const char *j,const char *a,char *r,size_t n,int *s) {++cell_calls;bool f=fail_wifi;fail_wifi=false;esp_err_t e=https_post(u,j,a,r,n,s);fail_wifi=f;return e;}
/* Compose wire UTC validation with real session/network authorization. Actual
 * worker final may_send/execute is separately tested by test_erp_journal.py. */
static bool authorized(const erp_gateway_command_t *c) {return network_manager_is_current(c->generation) && server_session_command_allowed(c->generation) && erp_gateway_command_is_current(c);}
static void handshake(void) {assert(server_session_tick(false,false,false)==ESP_OK);assert(!server_session_ready());assert(server_session_tick(false,false,false)==ESP_OK);assert(server_session_ready());}
static void pdp_telemetry(void)
{
    static const char *const states[]={"unknown","inactive","active_without_address","ready"};
    for (unsigned i=0;i<4;++i) {
        snapshot_pdp_state=(ml307_pdp_state_t)i;
        char snapshot[1536];assert(telemetry_snapshot(snapshot,sizeof snapshot,NETWORK_CELLULAR)==ESP_OK);
        cJSON *json=cJSON_Parse(snapshot);assert(json);
        const cJSON *cell=cJSON_GetObjectItemCaseSensitive(json,"cellular");
        assert(!strcmp(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cell,"pdpState")),states[i]));
        assert(cJSON_GetObjectItemCaseSensitive(cell,"pdpContextCount")->valuedouble==3);
        const cJSON *cid=cJSON_GetObjectItemCaseSensitive(cell,"activeCid");
        const cJSON *v4=cJSON_GetObjectItemCaseSensitive(cell,"ipv4"), *v6=cJSON_GetObjectItemCaseSensitive(cell,"ipv6");
        if (i==ML307_PDP_READY) {
            assert(cJSON_IsNumber(cid) && cid->valuedouble==7);
            assert(!strcmp(cJSON_GetStringValue(v4),"10.23.45.67"));
            assert(!strcmp(cJSON_GetStringValue(v6),"2001:db8:1234:5678:9abc:def0:1234:5678"));
        } else assert(cJSON_IsNull(cid) && cJSON_IsNull(v4) && cJSON_IsNull(v6));
        cJSON_Delete(json);
    }
    snapshot_cid=0;char snapshot[1536];
    assert(telemetry_snapshot(snapshot,sizeof snapshot,NETWORK_CELLULAR)==ESP_OK);
    assert(strstr(snapshot,"\"activeCid\":0") && !strstr(snapshot,"\"activeCid\":null"));
    assert(telemetry_snapshot(snapshot,32,NETWORK_CELLULAR)==ESP_ERR_INVALID_SIZE);
    snapshot_pdp_state=ML307_PDP_UNKNOWN;snapshot_cid=7;
    puts("network/session production C tests: PASS (PDP telemetry four states, selected CID7/CID0 dual-stack, non-ready address suppression, bounded snapshot)");
}
/* Advance only the real production manager/session monotonic clock. No copied
 * state machine, sleeps or test-only reset hooks: worker ticks and direct posts
 * must both remain silent during standalone retry backoff. */
static void standalone_wifi_backoff(void)
{
    static const int64_t delays[] = {1000000,2000000,4000000,8000000,16000000,32000000,60000000,60000000,60000000};
    set_cell_up(false);wifi=50000;network_manager_invalidate();network_manager_refresh();
    assert(server_session_init()==ESP_OK);fail_wifi=true;
    char response[128];int status;
    for (unsigned i=0;i<sizeof delays/sizeof delays[0];++i) {
        unsigned calls=wifi_calls, cells=cell_calls;
        uint32_t epoch=network_manager_generation();
        assert(server_session_tick(false,false,false)==ESP_ERR_TIMEOUT);
        assert(wifi_calls==calls+1 && cell_calls==cells);
        assert(network_manager_transport()==NETWORK_NONE && !network_manager_is_current(epoch));
        for (unsigned tick=0;tick<4;++tick) {
            assert(server_session_tick(false,false,false)==ESP_ERR_INVALID_STATE);
            assert(network_manager_post("https://example.com/x","{}","Bearer secret",response,sizeof response,&status)==ESP_ERR_INVALID_STATE);
        }
        now_us+=delays[i]-1;network_manager_refresh();
        assert(network_manager_transport()==NETWORK_NONE);
        assert(server_session_tick(false,false,false)==ESP_ERR_INVALID_STATE);
        assert(wifi_calls==calls+1 && cell_calls==cells);
        ++now_us;network_manager_refresh();assert(network_manager_transport()==NETWORK_WIFI);
    }
    /* A real successful two-phase session clears the saturated failure count. */
    fail_wifi=false;handshake();fail_wifi=true;
    assert(network_manager_post("https://example.com/x","{}","Bearer secret",response,sizeof response,&status)==ESP_ERR_TIMEOUT);
    now_us+=999999;network_manager_refresh();assert(network_manager_transport()==NETWORK_NONE);
    ++now_us;network_manager_refresh();assert(network_manager_transport()==NETWORK_WIFI);
    assert(server_session_tick(false,false,false)==ESP_ERR_TIMEOUT); /* next delay = 2s */
    /* A fresh WiFi epoch cancels even an unexpired retry deadline. */
    ++wifi;network_manager_refresh();assert(network_manager_transport()==NETWORK_WIFI);
    assert(server_session_tick(false,false,false)==ESP_ERR_TIMEOUT); /* reset to 1s */
    now_us+=999999;network_manager_refresh();assert(network_manager_transport()==NETWORK_NONE);
    ++now_us;fail_wifi=false;handshake();
    /* Invalid application ACK, not just transport failure, also backs off. */
    network_manager_invalidate();bad_ack=true;
    assert(server_session_tick(false,false,false)==ESP_ERR_INVALID_RESPONSE);
    bad_ack=false;unsigned calls=wifi_calls;
    now_us+=999999;assert(server_session_tick(false,false,false)==ESP_ERR_INVALID_STATE);
    assert(wifi_calls==calls && network_manager_transport()==NETWORK_NONE);
    ++now_us;handshake();
    puts("network/session production C tests: PASS (no-cell 1/2/4/8/16/32/60s capped backoff, zero requests before deadline, exact-deadline retry, epoch/session reset, invalid ACK backoff)");
}
int main(void)
{
    assert(erp_gateway_init()==ESP_OK);assert(server_session_init()==ESP_OK);network_manager_refresh();
    assert(!network_manager_server_online());erp_gateway_command_t command;bool present;
    assert(erp_gateway_poll(&command,&present)==ESP_OK && present);
    assert(erp_gateway_command_is_current(&command) && !authorized(&command)); /* wire lease != authority */
    handshake();assert(network_manager_server_online());
    event_wrong_ack=true;assert(telemetry_upload_one()==ESP_ERR_INVALID_RESPONSE && event_deletes==0);
    event_wrong_ack=false;assert(telemetry_upload_one()==ESP_OK && event_deletes==1);
    char snapshot[1536];assert(telemetry_snapshot(snapshot,sizeof snapshot,NETWORK_WIFI)==ESP_OK);assert(strstr(snapshot,"\"rssiDbm\":-65") && strstr(snapshot,"\"durable\":1") && strstr(snapshot,"\"freeHeapBytes\":123456") && strstr(snapshot,"\"fc10AckCountBoot\":4294967295") && strstr(snapshot,"\"unknownCountBoot\":7") && strstr(snapshot,"\"result\":\"unknown\""));
    assert(erp_gateway_poll(&command,&present)==ESP_OK && present);assert(authorized(&command));
    uint32_t old=command.generation;
    now_us += 1000000;
    server_session_poll_response(old + 1);
    unsigned before_poll = network_manager_last_ack_sec();
    server_session_poll_response(old);
    assert(network_manager_last_ack_sec() == (unsigned)(now_us / 1000000));
    assert(network_manager_last_ack_sec() > before_poll);
    wifi=0;network_manager_invalidate();assert(!server_session_command_allowed(old));assert(!authorized(&command));
    wifi=2;network_manager_refresh();handshake();assert(!authorized(&command));
    old=server_session_generation();now_us+=11000000;assert(server_session_tick(true,true,false)==ESP_OK);assert(!server_session_command_allowed(old));assert(!server_session_ready());assert(server_session_tick(true,true,false)==ESP_OK);
    network_manager_invalidate();bad_ack=true;assert(server_session_tick(false,false,false)==ESP_ERR_INVALID_RESPONSE);assert(!server_session_ready());bad_ack=false;
    now_us+=60000000;corrupt_request=1;assert(server_session_tick(false,false,false)==ESP_ERR_INVALID_RESPONSE);assert(!server_session_ready());corrupt_request=0;
    now_us+=60000000;corrupt_nonce=1;assert(server_session_tick(false,false,false)==ESP_ERR_INVALID_RESPONSE);assert(!server_session_ready());corrupt_nonce=0;
    now_us+=60000000;change_during_post=true;assert(server_session_tick(false,false,false)!=ESP_OK);assert(!server_session_ready());change_during_post=false;wifi=3;network_manager_refresh();
    /* Real production route core with injected VERIFIED cellular transport:
     * no automatic replay, new generation, 60s WiFi recovery hysteresis. */
    now_us+=61000000;set_cell_up(true);network_manager_set_cell_transport(cell_post);network_manager_refresh();fail_wifi=true;
    char response[1024];int status;old=network_manager_generation();unsigned calls=wifi_calls;
    assert(network_manager_post("https://example.com/x","{}","Bearer secret",response,sizeof response,&status)==ESP_ERR_TIMEOUT);
    assert(wifi_calls==calls+1 && cell_calls==0);assert(!network_manager_is_current(old));assert(network_manager_transport()==NETWORK_CELLULAR);
    assert(network_manager_post("https://example.com/x","{}","Bearer secret",response,sizeof response,&status)==ESP_OK);assert(cell_calls==1);
    lease_ms=120000;handshake();
    old=network_manager_generation();wifi=0;network_manager_refresh();assert(network_manager_transport()==NETWORK_CELLULAR && network_manager_generation()==old && server_session_ready());
    wifi=4;network_manager_refresh();assert(network_manager_transport()==NETWORK_CELLULAR && network_manager_generation()==old && server_session_ready());
    assert(!network_manager_wifi_recovery_due()); /* link epoch must not expedite probe */
    advance_cell_time(59000000);network_manager_refresh();assert(network_manager_transport()==NETWORK_CELLULAR);
    now_us+=1000001;old=network_manager_generation();network_manager_refresh();assert(network_manager_transport()==NETWORK_CELLULAR);assert(network_manager_generation()==old);assert(network_manager_state()==NETWORK_RECOVERING);
    assert(server_session_tick(true,true,false)==ESP_OK); /* WiFi probe fails, cell heartbeat succeeds. */
    assert(network_manager_transport()==NETWORK_CELLULAR && network_manager_generation()==old && server_session_ready());
    calls=wifi_calls-cell_calls;advance_cell_time(59999999);
    assert(!network_manager_wifi_recovery_due());
    assert(server_session_tick(true,true,false)==ESP_OK);
    assert(wifi_calls-cell_calls==calls && network_manager_generation()==old && server_session_ready());
    ++now_us;fail_wifi=false;assert(network_manager_wifi_recovery_due());
    assert(server_session_tick(true,true,false)==ESP_OK); /* BOTH independent candidate ACKs then cutback. */
    assert(network_manager_transport()==NETWORK_WIFI);assert(!network_manager_is_current(old));assert(!server_session_ready());
    assert(server_session_tick(true,true,false)==ESP_OK && server_session_ready());
    /* Explicit legacy only: valid ERP application response establishes readiness. */
    protocol=0;network_manager_invalidate();assert(server_session_init()==ESP_OK);assert(server_session_tick(true,true,false)==ESP_OK);
    assert(erp_gateway_poll(&command,&present)==ESP_OK && present);assert(!authorized(&command));
    server_session_poll_response(command.generation);assert(authorized(&command));
    ml307_status_t modem={0};ml307_at_parse_line(&modem,"+CPIN: READY");ml307_at_parse_line(&modem,"+CEREG: 0,5");ml307_at_parse_line(&modem,"+CGATT: 1");
    assert(modem.sim_ready && modem.registered && modem.attached);ml307_at_parse_line(&modem,"+CEREG: 0");assert(!modem.registered);
    ml307_at_parse_line(&modem,"+CSQ: 31,99");assert(modem.rssi==31);ml307_at_parse_line(&modem,"+CPIN: SIM PIN");assert(!modem.sim_ready && !modem.attached);
    assert(!ml307_at_https_available());
    ml307_http_response_t http;ml307_http_begin(&http,0);
    assert(ml307_http_feed_frame(&http,"OK",2)==ESP_OK && http.state==ML307_HTTP_WAIT_RECV);
    const char recv[]="+MHTTPURC: \"recv\",0,200,42,5";
    assert(ml307_http_feed_frame(&http,recv,sizeof recv-1)==ESP_OK);
    const char read[]="+MHTTPREAD: 0,1,0,5,a\nOKb";
    assert(ml307_http_feed_frame(&http,read,sizeof read-1)==ESP_OK && http.used==5 && http.state==ML307_HTTP_WAIT_OK);
    assert(ml307_http_feed_frame(&http,"OK",2)==ESP_OK && http.state==ML307_HTTP_COMPLETE);
    assert(!memcmp(http.body,"a\nOKb",5));
    ml307_http_begin(&http,0);assert(ml307_http_feed_frame(&http,recv,sizeof recv-1)==ESP_OK);
    const char short_read[]="+MHTTPREAD: 0,1,0,5,abc";assert(ml307_http_feed_frame(&http,short_read,sizeof short_read-1)!=ESP_OK && http.state==ML307_HTTP_FAILED);
    ml307_http_begin(&http,0);const char error[]="+MHTTPURC: \"err\",0,7";assert(ml307_http_feed_frame(&http,error,sizeof error-1)!=ESP_OK);
    protocol=1;assert(server_session_init()==ESP_OK);network_manager_invalidate();handshake();
    assert(erp_gateway_poll(&command,&present)==ESP_OK && present);erp_gateway_command_t stale=command;
    for (unsigned cycle=0;cycle<10000;++cycle) {
        network_manager_invalidate();wifi=cycle+10;network_manager_refresh();
        assert(!authorized(&stale) && !server_session_command_allowed(stale.generation));handshake();
        assert(!authorized(&stale) && !server_session_command_allowed(stale.generation));
    }
    assert(erp_gateway_poll(&command,&present)==ESP_OK && present);
    fail_rng=true;assert(server_session_tick(true,true,false)==ESP_FAIL);assert(!server_session_ready() && !authorized(&command));
    fail_rng=false;handshake();assert(!authorized(&command));
    pdp_telemetry();standalone_wifi_backoff();
    /* Readiness has one authority: authenticated epoch AND current transport. */
    wifi=0;set_cell_up(true);network_manager_refresh();
    assert(network_manager_transport()==NETWORK_CELLULAR);
    old=network_manager_generation();network_manager_server_result(old,true);
    assert(network_manager_server_online());network_manager_defer_wifi_recovery();
    assert(network_manager_state()==NETWORK_SERVER_READY);
    set_cell_up(false); /* Availability can disappear before refresh/invalidate. */
    assert(!network_manager_server_online());network_manager_defer_wifi_recovery();
    assert(network_manager_state()==NETWORK_RECOVERING);
    network_manager_invalidate();network_manager_server_result(old,true);
    network_manager_server_result(0,true);assert(!network_manager_server_online());
    set_cell_up(true);network_manager_refresh();assert(!network_manager_server_online());
    network_manager_server_result(network_manager_generation(),true);
    assert(network_manager_server_online());
    puts("network/session production C tests: PASS (10000 invalidation/recovery cycles)\nnetwork/session production C tests: PASS (strict 2-phase, stale generations, lease expiry, malformed ACK, in-flight disconnect, cellular injection fallback/hysteresis, explicit legacy, AT URCs)");return 0;
}
