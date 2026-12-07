#include "r1_diagnostics.h"
#include "adh_local.h"
#include "event_journal.h"
#include "config_store.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const char boot[]="11111111111111111111111111111111";
static char expected_type[40], observed_message[33], observed_chunk[33], last_seq[21], response[32];
static unsigned sent, reboot, leases, releases, durable;
static int64_t stamp=1;
static int log_level=3;
static bool allow_lease=true, allow_commit=true, allow_send=true;
static int loopback_owner;
#define LINK ((r1_link_t *)&loopback_owner)

int64_t esp_timer_get_time(void) {return stamp;}
int64_t r1_link_utc_ms(void) {return INT64_C(1764547200000)+stamp/1000;}
unsigned esp_get_minimum_free_heap_size(void) {return 20000;}
unsigned uxTaskGetStackHighWaterMark(void *p) {assert(!p); return 3000;}
void esp_restart(void) {assert(leases>releases && durable>reboot); ++reboot;}
void esp_log_level_set(const char *label,int level) {assert(!strcmp(label,"r1_worker")); log_level=level;}
uint32_t config_store_revision(void) {return 9;}
network_transport_t network_manager_transport(void) {return NETWORK_WIFI;}
esp_err_t event_journal_get_stats(event_journal_stats_t *s) {*s=(event_journal_stats_t){.durable_count=1}; return ESP_OK;}
esp_err_t event_journal_append(uint16_t kind,const void *p,size_t n,uint64_t ms,event_journal_record_t *unused)
{
    (void)kind; (void)ms; (void)unused;
    assert(n<=128 && n>0 && strstr(p,"diagnostic_restart") && leases>releases);
    if (!allow_commit) return ESP_FAIL;
    ++durable; return ESP_OK;
}
esp_err_t adh_local_maintenance_acquire(void) {if(!allow_lease)return ESP_FAIL; ++leases;return ESP_OK;}
void adh_local_maintenance_release(void) {assert(leases>releases);++releases;}
esp_err_t telemetry_snapshot(char *dst,size_t cap,network_transport_t n)
{assert(n==NETWORK_WIFI); return snprintf(dst,cap,"{\"test\":true}")>0 ? ESP_OK:ESP_FAIL;}

bool r1_link_random_id(char id[33])
{
    static unsigned v;
    snprintf(id,33,"%032x",++v);
    return true;
}

esp_err_t r1_link_send(r1_link_t *link,const char *type,const char *corr,const cJSON *p,char id[33])
{
    assert(link==LINK && !strcmp(expected_type,type));
    if (!strcmp(type,"DIAG_RESPONSE")) {
        assert(r1_wire_hex(corr,32));
        snprintf(response,sizeof response,"%s",r1_wire_string(p,"status"));
        assert(cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(p,"details")));
    } else {
        assert(!*corr && id);
        snprintf(observed_chunk,sizeof observed_chunk,"%s",r1_wire_string(p,"chunkId"));
        snprintf(last_seq,sizeof last_seq,"%s",r1_wire_string(p,"lastSeq"));
        assert(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(p,"records"))<=6);
    }
    if (id) { assert(r1_link_random_id(id)); memcpy(observed_message,id,33); }
    ++sent;
    return allow_send ? ESP_OK : ESP_FAIL;
}

static bool request(const char *payload,const char *id,bool safe)
{
    cJSON *p=r1_wire_json(payload,strlen(payload));
    assert(p); strcpy(expected_type,"DIAG_RESPONSE");
    r1_wire_t m={.type="DIAG_REQUEST",.id=id,.payload=p,.expires_ms=r1_link_utc_ms()+30000};
    bool ok=r1_diag_handle(LINK,&m,safe,boot);
    cJSON_Delete(p); return ok;
}

static void ack(const char *correlation)
{
    cJSON *p=cJSON_CreateObject(); assert(p);
    assert(cJSON_AddStringToObject(p,"chunkId",observed_chunk)); assert(cJSON_AddStringToObject(p,"lastSeq",last_seq));
    r1_wire_t m={.type="LOG_ACK",.correlation=correlation,.payload=p};
    assert(r1_diag_handle(LINK,&m,false,boot)); cJSON_Delete(p);
}

int main(void)
{
    const char *bad[]={"{\"scope\":\"diagnostics\",\"operation\":\"shell\"}",
                       "{\"scope\":\"unrelated\",\"operation\":\"restart\"}",
                       "{\"scope\":\"diagnostics\",\"operation\":\"restart\",\"command\":\"FC10\"}"};
    for(unsigned i=0;i<3;i++){char id[33]; assert(r1_link_random_id(id)); assert(request(bad[i],id,true)); assert(!strcmp(response,"denied"));}
    assert(leases==0 && reboot==0);
    char id[33]; assert(r1_link_random_id(id));
    const char *log="{\"scope\":\"diagnostics\",\"operation\":\"log_level\",\"level\":4,\"durationMs\":1000}";
    assert(request(log,id,true) && log_level==4 && !strcmp(response,"ok"));
    assert(request(log,id,true) && !strcmp(response,"denied"));
    stamp=1000002; assert(r1_diag_tick(NULL,boot) && log_level==3);
    const char *restart="{\"scope\":\"diagnostics\",\"operation\":\"restart\"}";
    assert(r1_link_random_id(id)); assert(request(restart,id,false) && !strcmp(response,"busy") && reboot==0);
    allow_lease=false; assert(r1_link_random_id(id)); assert(request(restart,id,true) && !strcmp(response,"busy") && reboot==0);
    allow_lease=true; allow_commit=false; assert(r1_link_random_id(id)); assert(request(restart,id,true) && !strcmp(response,"busy"));
    assert(leases==releases && reboot==0);
    allow_commit=true; allow_send=false; assert(r1_link_random_id(id)); assert(!request(restart,id,true) && reboot==0);
    allow_send=true; assert(r1_link_random_id(id)); assert(request(restart,id,true) && reboot==1 && leases==releases);
    for(unsigned i=0;i<10000;i++)r1_diag_note("route_promoted");
    assert(r1_link_random_id(id));assert(request("{\"scope\":\"diagnostics\",\"operation\":\"logs\"}",id,false));
    strcpy(expected_type,"LOG_CHUNK"); assert(r1_diag_tick(LINK,boot)); char shared[33], prior[33];
    memcpy(shared,observed_chunk,sizeof shared);memcpy(prior,observed_message,sizeof prior);
    r1_diag_disconnect(); assert(r1_diag_tick(LINK,boot)); assert(!strcmp(shared,observed_chunk));
    ack(prior); stamp+=5000001;assert(r1_diag_tick(LINK,boot));assert(!strcmp(shared,observed_chunk));
    ack(observed_message); assert(r1_diag_tick(LINK,boot));assert(strcmp(shared,observed_chunk));
    for(unsigned i=0;i<6;i++){ack(observed_message);assert(r1_diag_tick(LINK,boot));}
    unsigned last=sent; stamp+=5000001;assert(r1_diag_tick(LINK,boot));assert(sent==last);
    puts("R1 diagnostics: deny unsafe commands, guarded restart, finite ring pressure, exact chunk ACK and reconnect");
    return 0;
}
