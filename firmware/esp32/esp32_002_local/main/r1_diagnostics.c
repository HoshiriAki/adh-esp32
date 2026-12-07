/* No printf interception: only allowlisted structured events enter the wire ring. */
#include "r1_diagnostics.h"
#include "adh_local.h"
#include "config_store.h"
#include "runtime_events.h"
#include "event_journal.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "telemetry.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RECORDS 32u
#define CHUNK 6u
#define RECENT 16u
static const char *const domain="r1_worker";
static const char *const events[]={"runtime_started","session_ready","route_promoted","diag_denied","diag_accepted","log_level_restored","session_lost"};
static struct { uint64_t seq, us; unsigned event; } ring[RECORDS];
static unsigned head, count;
static uint64_t sequence, last_sent;
static unsigned dropped;
static int64_t retry_at, restore_at;
static struct { char id[33]; int64_t expires_ms; } recent[RECENT];
static char chunk[33], message_id[33];
static bool want_logs;

void r1_diag_note(const char *which)
{
    if (!which) return;
    unsigned i;
    for (i=0;i<sizeof events/sizeof events[0];i++) if (!strcmp(events[i],which)) break;
    if (i==sizeof events/sizeof events[0] || sequence==UINT64_MAX) return;
    if (count==RECORDS) { if (dropped<UINT32_MAX) ++dropped; return; }
    unsigned tail=(head+count)%RECORDS;
    ring[tail].seq=++sequence;
    ring[tail].us=(uint64_t)esp_timer_get_time();
    ring[tail].event=i;
    ++count;
}

void r1_diag_disconnect(void) { message_id[0]=0; retry_at=0; r1_diag_note("session_lost"); }

static void decay(void)
{
    if (restore_at && esp_timer_get_time()>=restore_at) {
        restore_at=0;
        esp_log_level_set(domain,ESP_LOG_INFO);
        r1_diag_note("log_level_restored");
    }
}

static bool field(cJSON *p,const char *key,uint64_t n)
{
    char text[21]; snprintf(text,sizeof text,"%" PRIu64,n);
    return cJSON_AddStringToObject(p,key,text)!=NULL;
}

static bool push(r1_link_t *link,const char *type,const char *corr,cJSON *p,char out[33])
{
    esp_err_t e=p ? r1_link_send(link,type,corr,p,out) : ESP_ERR_NO_MEM;
    cJSON_Delete(p);
    return e==ESP_OK;
}

bool r1_diag_tick(r1_link_t *link,const char *boot)
{
    decay();
    int64_t now=esp_timer_get_time();
    if (!link || !want_logs || !count || now<retry_at) return true;
    cJSON *p=cJSON_CreateObject();
    if (!p) return false;
    if (!*chunk) {
        last_sent=ring[(head+(count<CHUNK ? count : CHUNK)-1)%RECORDS].seq;
        if (!r1_link_random_id(chunk)) { cJSON_Delete(p); return false; }
    }
    cJSON *rows=cJSON_AddArrayToObject(p,"records");
    if (!rows || !cJSON_AddStringToObject(p,"chunkId",chunk)|| !field(p,"firstSeq",ring[head].seq) || !field(p,"lastSeq",last_sent)) goto bad;
    for (unsigned i=0;i<count;i++) {
        unsigned at=(head+i)%RECORDS;
        if (ring[at].seq>last_sent) break;
        cJSON *row=cJSON_CreateObject();
        if (!row) goto bad;
        if (!cJSON_AddItemToArray(rows,row)) { cJSON_Delete(row); goto bad; }
        if (!cJSON_AddStringToObject(row,"bootId",boot) || !field(row,"seq",ring[at].seq) || !field(row,"uptimeMs",ring[at].us/1000) ||
            !cJSON_AddStringToObject(row,"component",domain) || !cJSON_AddStringToObject(row,"level","INFO") ||
            !cJSON_AddStringToObject(row,"event",events[ring[at].event])) goto bad;
    }
    retry_at=now+5000000;
    return push(link,"LOG_CHUNK","",p,message_id);
bad:
    cJSON_Delete(p);
    return false;
}

static cJSON *snapshot(void)
{
    char *text=malloc(3000);
    if (!text) return NULL;
    cJSON *p=telemetry_snapshot(text,3000,network_manager_transport())==ESP_OK ? r1_wire_json(text,strlen(text)) : NULL;
    free(text);
    event_journal_stats_t stats={0};
    bool event_ok=event_journal_get_stats(&stats)==ESP_OK;
    if (!p || !cJSON_AddNumberToObject(p,"minimumFreeHeap",esp_get_minimum_free_heap_size()) ||
        !cJSON_AddNumberToObject(p,"workerStackFree",uxTaskGetStackHighWaterMark(NULL)) ||
        !cJSON_AddNumberToObject(p,"logBuffered",count) || !cJSON_AddNumberToObject(p,"logDropped",dropped) ||
        !cJSON_AddNumberToObject(p,"configRevision",config_store_revision()) ||
        !cJSON_AddBoolToObject(p,"eventJournalAvailable",event_ok) ||
        !cJSON_AddNumberToObject(p,"eventDurable",stats.durable_count) || !cJSON_AddNumberToObject(p,"eventStaged",stats.staged_count)) {
        cJSON_Delete(p); return NULL;
    }
    return p;
}

bool r1_diag_handle(r1_link_t *link,const r1_wire_t *m,bool safe,const char *boot)
{
    decay();
    if (!strcmp(m->type,"LOG_ACK")) {
        const char *cid=r1_wire_string(m->payload,"chunkId"),*ls=r1_wire_string(m->payload,"lastSeq");
        char expected[21]; snprintf(expected,sizeof expected,"%" PRIu64,last_sent);
        if (*message_id && cid && ls && cJSON_GetArraySize(m->payload)==2 && !strcmp(cid,chunk) &&
            !strcmp(m->correlation,message_id) && !strcmp(ls,expected)) {
            while (count && ring[head].seq<=last_sent) { head=(head+1)%RECORDS; --count; }
            chunk[0]=message_id[0]=0; retry_at=0;
            if (!count) want_logs=false;
        }
        return true;
    }
    const char *op=r1_wire_string(m->payload,"operation"),*scope=r1_wire_string(m->payload,"scope");
    const char *result="denied", *shown="unsupported";
    bool restart=false, duplicate=false;
    cJSON *details=NULL;
    int64_t now=r1_link_utc_ms();
    unsigned empty=RECENT;
    for (unsigned i=0;i<RECENT;i++) {
        if (recent[i].expires_ms<=now) empty=i;
        else if (!strcmp(recent[i].id,m->id)) duplicate=true;
    }
    if (op && scope && !strcmp(scope,"diagnostics") && !duplicate && empty<RECENT && now && m->expires_ms>now) {
        memcpy(recent[empty].id,m->id,33);
        recent[empty].expires_ms=m->expires_ms;
        unsigned fields=(unsigned)cJSON_GetArraySize(m->payload);
        if (fields==2 && (!strcmp(op,"snapshot") || !strcmp(op,"health"))) {
            shown=op; details=snapshot(); result=details ? "ok" : "busy";
        } else if (fields==2 && !strcmp(op,"logs")) {
            shown=op; result="ok"; want_logs=true;
        } else if (fields==2 && !strcmp(op,"restart")) {
            shown=op; result=safe ? "ok":"busy"; restart=safe;
        } else if (fields==4 && !strcmp(op,"log_level")) {
            int64_t level,duration;
            shown=op;
            if (r1_wire_int(m->payload,"level",0,4,&level) && r1_wire_int(m->payload,"durationMs",1000,60000,&duration)) {
                esp_log_level_set(domain,(esp_log_level_t)level);
                restore_at=esp_timer_get_time()+duration*1000;
                result="ok";
            } else result="invalid";
        }
    }
    if (restart) {
        /* Keep the non-blocking ADH lease through the durable audit and actual reset.
         * On any failure release it; an acknowledged request is not a physical action. */
        restart=adh_local_maintenance_acquire()==ESP_OK;
        if (restart) {
            char event[128];
            int n=snprintf(event,sizeof event,"{\"kind\":\"diagnostic_restart\",\"requestId\":\"%s\"}",m->id);
            if (n<0 || (size_t)n>=sizeof event || event_journal_append(RUNTIME_EVENT_SESSION,event,(size_t)n,
                    (uint64_t)esp_timer_get_time()/1000,NULL)!=ESP_OK) {
                adh_local_maintenance_release(); restart=false;
            }
        }
        if (!restart) result="busy";
    }
    r1_diag_note(!strcmp(result,"ok") ? "diag_accepted":"diag_denied");
    if (!details) details=cJSON_CreateObject();
    cJSON *p=cJSON_CreateObject();
    if (!p || !details || !cJSON_AddStringToObject(p,"operation",shown) || !cJSON_AddStringToObject(p,"status",result) ||
        !cJSON_AddItemToObject(p,"details",details)) {
        cJSON_Delete(p); cJSON_Delete(details);
        if (restart) adh_local_maintenance_release();
        return false;
    }
    bool sent=push(link,"DIAG_RESPONSE",m->id,p,NULL);
    if (restart) {
        if (sent) esp_restart();
        adh_local_maintenance_release();
    }
    (void)boot;
    return sent;
}
