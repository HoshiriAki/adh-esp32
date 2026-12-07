/* Production ERP owner. The R0 polling worker remains a host compatibility fixture. */
#include "erp_worker.h"
#include "adh_local.h"
#include "config_store.h"
#include "erp_journal.h"
#include "event_journal.h"
#include "ethernet_link.h"
#include "ml307_at.h"
#include "nvs.h"
#include "ota_service.h"
#include "r1_link.h"
#include "r1_diagnostics.h"
#include "runtime_random.h"
#include "telemetry.h"
#include "wifi_link.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const TAG = "r1_worker";
static atomic_bool started, activated, pause_requested, paused, receipt_pending, maintenance_busy;
static TaskHandle_t task;
static erp_journal_t journal;
static r1_credentials_t creds;
static r1_link_t *active;
static bool configured, failed, ota_committed;
static char result_ack[33], event_ack[33], event_id[EVENT_JOURNAL_ID_SIZE];
static int64_t result_next, event_next, status_next;
static uint32_t reconnects;
static esp_err_t last_connect_error;
static struct { r1_wire_command_t cmd; uint32_t generation; char delivery[33]; bool queued; } command;

void erp_worker_request_quiesce(bool request)
{
    if (!request) atomic_store(&paused,false);
    atomic_store(&pause_requested,request);
}

bool erp_worker_is_quiescent(void)
{
    return !atomic_load(&maintenance_busy) && (!atomic_load(&started) || !atomic_load(&activated) || atomic_load(&paused));
}

esp_err_t erp_worker_pending_receipt(bool *pending)
{
    if (!pending || !erp_worker_is_quiescent()) return ESP_ERR_INVALID_STATE;
    if (atomic_load(&started)) { *pending=atomic_load(&receipt_pending); return ESP_OK; }
    erp_journal_t saved;
    esp_err_t e=erp_journal_load(&saved);
    if (e==ESP_OK) *pending=saved.pending;
    return e;
}

static bool persist(const erp_journal_t *entry)
{
    esp_err_t e=erp_journal_save(entry);
    if (e!=ESP_OK) {
        /* A failed commit may have stored either revision. Don't send a final ACK or execute again. */
        failed=true;
        ESP_LOGE(TAG,"Durable operation state uncertain: %s",esp_err_to_name(e));
        return false;
    }
    journal=*entry;
    atomic_store(&receipt_pending,entry->pending);
    return true;
}

static void clock_refresh(void)
{
    static bool native_started;
    static int64_t retry_at;
    network_transport_t route=network_manager_transport();
    int64_t now=esp_timer_get_time();
    if (native_started || now<retry_at || (route!=NETWORK_WIFI && route!=NETWORK_ETHERNET)) return;
    const esp_sntp_config_t config=ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
    native_started=esp_netif_sntp_init(&config)==ESP_OK;
    retry_at=now+15000000;
}

static bool admitted(void)
{
    return active && !failed && !atomic_load(&pause_requested) && !ota_committed &&
        network_manager_is_current(r1_link_generation(active)) && network_manager_server_online();
}

static bool send_payload(const char *kind,const char *corr,cJSON *p,char sent_id[33])
{
    esp_err_t e=p ? r1_link_send(active,kind,corr,p,sent_id) : ESP_ERR_NO_MEM;
    cJSON_Delete(p);
    return e==ESP_OK;
}

static cJSON *one(const char *key,const char *val)
{
    cJSON *p=cJSON_CreateObject();
    if (!p || !cJSON_AddStringToObject(p,key,val)) { cJSON_Delete(p); return NULL; }
    return p;
}

static bool eq(const char *a,const char *b) { return a && b && !strcmp(a,b); }
static const char *name(erp_gateway_outcome_t r)
{
    return r==ERP_GATEWAY_ACCEPTED ? "accepted" : r==ERP_GATEWAY_NOT_SENT ? "not_sent" : "unknown";
}

static bool send_result(const erp_journal_t *r,char only_ack[33])
{
    cJSON *p=one("commandId",r->id);
    if (!p || !cJSON_AddStringToObject(p,"outcome",name(r->outcome)) ||
        !cJSON_AddFalseToObject(p,"mechanicalConfirmed")) { cJSON_Delete(p); return false; }
    return send_payload("COMMAND_RESULT","",p,only_ack);
}

static bool pending_result(void)
{
    if (!journal.pending || command.queued || esp_timer_get_time()<result_next) return true;
    result_next=esp_timer_get_time()+5000000;
    return send_result(&journal,result_ack);
}

static bool complete(erp_gateway_outcome_t result)
{
    erp_journal_t done=journal;
    command.queued=false;
    done.outcome=result;
    result_next=0;
    result_ack[0]=0;
    return persist(&done);
}

static bool match_result_ack(const r1_wire_t *m)
{
    if (!journal.pending || command.queued || !*result_ack || !eq(m->correlation,result_ack) ||
        cJSON_GetArraySize(m->payload)!=2 || !eq(r1_wire_string(m->payload,"commandId"),journal.id) ||
        !eq(r1_wire_string(m->payload,"outcome"),name(journal.outcome))) return true;
    erp_journal_t next=journal; next.pending=false;
    return persist(&next);
}

static bool can_execute(const void *unused)
{
    (void)unused;
    int64_t now=r1_link_utc_ms();
    return command.queued && admitted() && command.generation==r1_link_generation(active) && now &&
        now<command.cmd.expires_ms && command.cmd.expires_ms-now<=17000;
}

static bool consume_command(void)
{
    if (!command.queued) return true;
    if (!can_execute(NULL)) return complete(ERP_GATEWAY_NOT_SENT);
    /* Existing ADH owner executes fresh identity and checks the fence under the HX118 lock. */
    adh_open_result_t result=adh_open_e100_if((uint8_t)command.cmd.row,(uint8_t)command.cmd.column,can_execute,NULL);
    return complete(result==ADH_OPEN_ACCEPTED ? ERP_GATEWAY_ACCEPTED : result==ADH_OPEN_UNKNOWN ?
                    ERP_GATEWAY_UNKNOWN : ERP_GATEWAY_NOT_SENT);
}

static bool delivery(const r1_wire_t *m)
{
    r1_wire_command_t c;
    if (!r1_wire_command(m,creds.site,r1_link_utc_ms(),&c)) return false;
    erp_journal_t retained;
    if (erp_journal_find(c.id,&retained)) {
        if (retained.expires_at_ms!=c.expires_ms) return false;
        if (command.queued && !strcmp(c.id,command.cmd.id))
            return send_payload("COMMAND_RECEIVED",m->id,one("commandId",c.id),NULL);
        /* A replay has no new actuation authority. Don't overwrite the current expected ACK. */
        if (journal.pending && !strcmp(c.id,journal.id)) { result_next=0; return pending_result(); }
        return send_result(&retained,NULL);
    }
    if (journal.pending || ota_committed || !admitted() || erp_journal_has_unknown() || c.expires_ms<=journal.expires_at_ms) {
        cJSON *state=one("commandId",c.id);
        if (!state || !cJSON_AddStringToObject(state,"state","deferred")) { cJSON_Delete(state); return false; }
        return send_payload("COMMAND_STATE",m->id,state,NULL);
    }
    erp_journal_t intent={.expires_at_ms=c.expires_ms,.outcome=ERP_GATEWAY_UNKNOWN,.pending=true};
    memcpy(intent.id,c.id,sizeof intent.id);
    if (!persist(&intent)) return false;
    if (!send_payload("COMMAND_RECEIVED",m->id,one("commandId",c.id),NULL)) {
        /* This owner has not queued or invoked HX118. Persist a known non-action,
         * not a physical UNKNOWN caused solely by losing the receipt transport.
         * If the write is uncertain, persist() fences this worker and the prior
         * durable UNKNOWN still protects crash recovery. */
        (void)complete(ERP_GATEWAY_NOT_SENT);
        return false;
    }
    adh_local_status_t controller;
    adh_local_status(&controller);
    if (!controller.online || !controller.qualified || controller.busy || !admitted()) return complete(ERP_GATEWAY_NOT_SENT);
    command.cmd=c;
    memcpy(command.delivery,m->id,sizeof command.delivery);
    command.generation=m->identity.generation;
    command.queued=true;
    if (!send_payload("COMMAND_ACCEPTED",m->id,one("commandId",c.id),NULL)) {
        /* No physical invocation yet. Keep the write-ahead UNKNOWN if storage is uncertain. */
        (void)complete(ERP_GATEWAY_NOT_SENT);
        return false;
    }
    return true;
}

static bool cancel(const r1_wire_t *m)
{
    const char *id=r1_wire_string(m->payload,"commandId");
    if (cJSON_GetArraySize(m->payload)!=1 || !r1_wire_uuid(id)) return false;
    if (command.queued && !strcmp(id,command.cmd.id)) return complete(ERP_GATEWAY_NOT_SENT);
    erp_journal_t known;
    if (erp_journal_find(id,&known)) {
        if (journal.pending && !strcmp(id,journal.id)) { result_next=0; return pending_result(); }
        return send_result(&known,NULL);
    }
    cJSON *p=one("commandId",id);
    if (!p || !cJSON_AddStringToObject(p,"state","cancel_refused")) { cJSON_Delete(p); return false; }
    return send_payload("COMMAND_STATE",m->id,p,NULL);
}

static bool upload_event(void)
{
    if (esp_timer_get_time()<event_next) return true;
    event_journal_record_t e;
    if (event_journal_peek(&e)!=ESP_OK) return true;
    if (e.payload_len>EVENT_JOURNAL_PAYLOAD_MAX) return false;
    char sequence[21], uptime[21], payload[2*EVENT_JOURNAL_PAYLOAD_MAX+1];
    static const char chars[]="0123456789abcdef";
    snprintf(sequence,sizeof sequence,"%" PRIu64,e.sequence);
    snprintf(uptime,sizeof uptime,"%" PRIu64,e.uptime_ms);
    for (unsigned i=0;i<e.payload_len;i++) { payload[2*i]=chars[e.payload[i]>>4]; payload[2*i+1]=chars[e.payload[i]&15]; }
    payload[2*e.payload_len]=0;
    cJSON *p=one("eventId",e.id);
    if (!p || !cJSON_AddStringToObject(p,"sequence",sequence) || !cJSON_AddStringToObject(p,"uptimeMs",uptime) ||
        !cJSON_AddNumberToObject(p,"type",e.type) || !cJSON_AddStringToObject(p,"payloadHex",payload)) {
        cJSON_Delete(p); return false;
    }
    memcpy(event_id,e.id,sizeof event_id);
    event_next=esp_timer_get_time()+5000000;
    return send_payload("EVENT","",p,event_ack);
}

static bool ota_safe(void *unused)
{
    (void)unused;
    return !journal.pending && !command.queued && !failed && !erp_journal_has_unknown() && !atomic_load(&pause_requested);
}

static bool push_status(const char *corr)
{
    char *buf=malloc(3500);
    if (!buf) return false;
    cJSON *p=telemetry_snapshot(buf,3500,network_manager_transport())==ESP_OK ? r1_wire_json(buf,strlen(buf)) : NULL;
    free(buf);
    const esp_app_desc_t *app=esp_app_get_description();
    const esp_partition_t *slot=esp_ota_get_running_partition();
    char wifi_ip[48];
    const bool wifi=wifi_link_get_ip(wifi_ip,sizeof wifi_ip);
    bool ethernet=false;
#if CONFIG_CAB_ETHERNET_W5500
    ethernet=ethernet_link_has_ip();
#endif
    if (!p || !cJSON_AddNumberToObject(p,"configRevision",config_store_revision()) ||
        !cJSON_AddStringToObject(p,"version",app->version) || !cJSON_AddStringToObject(p,"idfVersion",app->idf_ver) ||
        !cJSON_AddStringToObject(p,"buildDate",app->date) || !cJSON_AddStringToObject(p,"buildTime",app->time) ||
        !cJSON_AddStringToObject(p,"runningSlot",slot ? slot->label : "unknown") ||
        !cJSON_AddNumberToObject(p,"generation",r1_link_generation(active)) ||
        !cJSON_AddNumberToObject(p,"wssConnectAttempts",reconnects) ||
        !cJSON_AddNumberToObject(p,"lastWssConnectError",last_connect_error) ||
        !cJSON_AddNumberToObject(p,"workerStackFree",uxTaskGetStackHighWaterMark(NULL)) ||
        !cJSON_AddNumberToObject(p,"minimumFreeHeap",esp_get_minimum_free_heap_size()) ||
        !cJSON_AddBoolToObject(p,"pendingResult",journal.pending) ||
        !cJSON_AddBoolToObject(p,"unresolvedOutcome",erp_journal_has_unknown()) ||
        !cJSON_AddBoolToObject(p,"ethernetAddressed",ethernet) ||
        !cJSON_AddBoolToObject(p,"staAddressed",wifi) || !cJSON_AddStringToObject(p,"staAddress",wifi ? wifi_ip : "")) {
        cJSON_Delete(p); return false;
    }
    return send_payload("DEVICE_STATUS",corr,p,NULL);
}

static bool push_ota_status(const char *corr,const char *override,esp_err_t error)
{
    ota_service_status_t s;
    ota_service_status(&s);
    cJSON *p=one("phase",override ? override : s.phase);
    if (!p || !cJSON_AddStringToObject(p,"version",s.version) || !cJSON_AddNumberToObject(p,"counter",s.counter) ||
        !cJSON_AddNumberToObject(p,"error",override ? error : s.last_result)) { cJSON_Delete(p); return false; }
    return send_payload("OTA_STATUS",corr,p,NULL);
}

static void lost(bool fault);

typedef struct {
    uint32_t generation;
    const r1_link_t *session; /* NULL only after a deliberate single-socket handoff. */
} ota_grant_t;

static bool ota_grant_current(void *ctx)
{
    const ota_grant_t *grant=ctx;
    return ota_safe(NULL) && network_manager_is_current(grant->generation) && network_manager_server_online() &&
        active==grant->session && (!active || r1_link_generation(active)==grant->generation);
}

static bool ota_announcement(const r1_wire_t *m)
{
    if (!ota_safe(NULL)) return push_ota_status(m->id,"deferred",ESP_ERR_INVALID_STATE);
    char *json=cJSON_PrintUnformatted(m->payload);
    if (!json) return false;
    const uint32_t generation=r1_link_generation(active);
    const char *authorization=erp_gateway_authorization();
    const bool pause_socket=network_manager_transport()==NETWORK_CELLULAR;
    atomic_store(&maintenance_busy,true);
    if (pause_socket) {
        /* Only one modem socket is supported. Release the authenticated control
         * stream for the approved bulk transfer; preserve the exact bearer lease.
         * This worker never admits a new command during the maintenance call. */
        if (!push_ota_status(m->id,"maintenance",ESP_OK)) {
            atomic_store(&maintenance_busy,false); free(json); return false;
        }
        lost(false);
    }
    ota_grant_t grant={.generation=generation,.session=active};
    esp_err_t e=ota_service_install_announced(json,strlen(json),creds.origin,authorization,generation,ota_grant_current,&grant);
    free(json);
    if (e==ESP_OK) ota_committed=true;
    else atomic_store(&maintenance_busy,false);
    if (pause_socket) {
        network_manager_invalidate(); /* next session must authenticate again */
        return true;
    }
    return push_ota_status(m->id,NULL,e);
}

static bool match_event_ack(const r1_wire_t *m)
{
    if (*event_ack && eq(m->correlation,event_ack) && cJSON_GetArraySize(m->payload)==1 &&
        eq(r1_wire_string(m->payload,"eventId"),event_id)) {
        if (event_journal_ack(event_id)!=ESP_OK) return false;
        event_ack[0]=0; event_next=0;
    }
    return true;
}

static bool handle(const r1_wire_t *m)
{
    if (!admitted()) return false;
    if (!strcmp(m->type,"COMMAND_DELIVERY")) return delivery(m);
    if (!strcmp(m->type,"COMMAND_CANCEL")) return cancel(m);
    if (!strcmp(m->type,"RESULT_ACK")) return match_result_ack(m);
    if (!strcmp(m->type,"HEARTBEAT")) return !m->payload->child;
    if (!strcmp(m->type,"EVENT_ACK")) return match_event_ack(m);
    if (!strcmp(m->type,"CONFIG_UPDATE")) {
        int64_t revision;
        return cJSON_GetArraySize(m->payload)==1 && r1_wire_int(m->payload,"revision",1,UINT32_MAX,&revision) && push_status(m->id);
    }
    if (!strcmp(m->type,"OTA_AVAILABLE")) return ota_announcement(m);
    if (!strcmp(m->type,"DIAG_REQUEST") || !strcmp(m->type,"LOG_ACK"))
        return r1_diag_handle(active,m,ota_safe(NULL),creds.boot);
    return false;
}

static void lost(bool fault)
{
    uint32_t old=r1_link_generation(active);
    r1_link_close(&active);
    if (old && fault) (void)network_manager_server_result(old,false);
    if (command.queued && !failed) (void)complete(ERP_GATEWAY_NOT_SENT);
    result_next=event_next=status_next=0;
    result_ack[0]=event_ack[0]=0;
    r1_diag_disconnect();
}

static bool connect_selected(void)
{
    uint32_t gen=network_manager_generation();
    if (!network_manager_handshaking(gen)) return false;
    network_transport_t route=network_manager_transport();
    if (reconnects<UINT32_MAX) ++reconnects;
    esp_err_t e=r1_link_open(route,gen,&creds,journal.pending?journal.id:"",&active);
    if (e==ESP_OK && (atomic_load(&pause_requested) || !network_manager_is_current(gen))) e=ESP_ERR_INVALID_STATE;
    if (e==ESP_OK) e=r1_link_activate(active);
    if (e==ESP_OK && !network_manager_server_result(gen,true)) e=ESP_ERR_INVALID_STATE;
    last_connect_error=e;
    if (e!=ESP_OK) {
        r1_link_close(&active);
        (void)network_manager_server_result(gen,false);
        return false;
    }
    r1_diag_note("session_ready");
    return true;
}

static bool try_promotion(void)
{
    if (command.queued || journal.pending) return true;
    const uint32_t base=r1_link_generation(active);
    const bool wired=network_manager_ethernet_recovery_due();
    if (!wired && !network_manager_wifi_recovery_due()) return true;
    uint32_t epoch=0;
#if CONFIG_CAB_ETHERNET_W5500
    if (wired) epoch=ethernet_link_session();
#endif
    if (!wired) epoch=wifi_link_session();
    r1_link_t *candidate=NULL;
    if (!epoch || base==UINT32_MAX || r1_link_open(wired ? NETWORK_ETHERNET : NETWORK_WIFI,
            base+1,&creds,"",&candidate)!=ESP_OK || atomic_load(&pause_requested)) {
        r1_link_close(&candidate);
        if (wired) network_manager_defer_ethernet_recovery(); else network_manager_defer_wifi_recovery();
        return true;
    }
    network_ethernet_promotion_t promotion={0};
    bool committed=wired ? network_manager_confirm_ethernet_recovery(base,epoch,&promotion) :
        network_manager_confirm_wifi_recovery(base,epoch);
    if (!committed) { r1_link_close(&candidate); return true; }
    lost(false);
    active=candidate;
    if (r1_link_activate(active)!=ESP_OK || !network_manager_server_result(base+1,true)) {
        if (wired) network_manager_reject_ethernet_recovery(promotion);
        lost(true);
        return false;
    }
    r1_diag_note("route_promoted");
    return true;
}

static void run(void *arg)
{
    (void)arg;
    while (!ulTaskNotifyTake(pdTRUE,portMAX_DELAY)) {}
    r1_diag_note("runtime_started");
    unsigned reconnect_failures=0;
    uint32_t retry_generation=0;
    for (;;) {
        if (ota_committed) {
            if (ota_service_persist_boot_commit()==ESP_OK) { lost(false); esp_restart(); }
            /* A full journal is not permission to reboot without the durable
             * marker. If the old authenticated native stream remains, drain
             * only exact event ACKs and keep command/diagnostic admission closed. */
            if (active && network_manager_is_current(r1_link_generation(active))) {
                r1_wire_t m={0};
                int n=r1_link_receive(active,&m);
                bool ok=n>=0 && (!n || strcmp(m.type,"EVENT_ACK") || match_event_ack(&m));
                r1_wire_drop(&m);
                if (!ok || !upload_event()) lost(false);
            }
            vTaskDelay(pdMS_TO_TICKS(1000)); continue;
        }
        if (atomic_load(&pause_requested)) {
            if (active) { lost(false); network_manager_invalidate(); }
            atomic_store(&paused,true);
            vTaskDelay(pdMS_TO_TICKS(50)); continue;
        }
        atomic_store(&paused,false);
        if (failed || !configured) { vTaskDelay(pdMS_TO_TICKS(250)); continue; }
        network_manager_refresh();
        clock_refresh();
        if (active && !admitted()) lost(false);
        if (!active) {
            if (!r1_link_utc_ms() || !connect_selected()) {
                const uint32_t gen=network_manager_generation();
                /* Route changes get a prompt attempt; repeated failure is bounded
                 * (including Cellular where the older POST backoff did not apply). */
                if (network_manager_transport()!=NETWORK_CELLULAR && gen!=retry_generation) reconnect_failures=0;
                retry_generation=gen;
                uint8_t jitter=0;
                if (runtime_random_fill(&jitter,sizeof jitter)!=ESP_OK) jitter=0;
                unsigned delay=1000u<<reconnect_failures;
                if (reconnect_failures<5) ++reconnect_failures;
                vTaskDelay(pdMS_TO_TICKS(delay + (unsigned)jitter)); continue;
            }
            reconnect_failures=0;
        }
        /* Give a cancellation already in the buffered stream a chance before bus admission. */
        bool was_queued=command.queued;
        r1_wire_t message={0};
        int got=r1_link_receive(active,&message);
        bool ok=got>=0 && (!got || handle(&message));
        r1_wire_drop(&message);
        if (ota_committed) {
            if (!ok) lost(false);
            continue;
        }
        if (!ok || !admitted()) { lost(true); continue; }
        if (was_queued && !consume_command()) { lost(true); continue; }
        if (!pending_result()) { lost(true); continue; }
        if (command.queued || journal.pending) continue;
        if (!upload_event() || !r1_diag_tick(active,creds.boot)) { lost(true); continue; }
        int64_t now=esp_timer_get_time();
        if (now>=status_next) {
            if (!push_status("") || !push_ota_status("",NULL,ESP_OK)) { lost(true); continue; }
            status_next=now+15000000;
        }
        (void)try_promotion();
    }
}

static esp_err_t credentials(void)
{
    esp_err_t e=erp_gateway_init();
    if (e!=ESP_OK) return e;
    creds.origin=erp_gateway_origin();
    const char *auth=erp_gateway_authorization();
    if (!auth || strncmp(auth,"Bearer ",7)!=0) return ESP_ERR_INVALID_STATE;
    creds.access_key=auth+7;
    size_t size=sizeof creds.site;
    e=config_store_get_str("erp_cfg","site_id",creds.site,&size);
    if (e==ESP_OK) { size=sizeof creds.device; e=config_store_get_str("device_cfg","device_id",creds.device,&size); }
    if (e==ESP_OK) { size=sizeof creds.model; e=config_store_get_str("device_cfg","model",creds.model,&size); }
    if (e==ESP_OK) { size=sizeof creds.hardware; e=config_store_get_str("device_cfg","hw_rev",creds.hardware,&size); }
    if (e==ESP_OK && !r1_link_random_id(creds.boot)) return ESP_ERR_INVALID_STATE;
    return e;
}

esp_err_t erp_worker_start(void)
{
    if (atomic_load(&started)) return ESP_ERR_INVALID_STATE;
    esp_err_t e=erp_journal_load(&journal);
    if (e!=ESP_OK) return e;
    atomic_store(&receipt_pending,journal.pending);
    e=credentials(); configured=e==ESP_OK;
    if (!configured && e!=ESP_ERR_NVS_NOT_FOUND) return e;
    e=ml307_at_start();
    if (e!=ESP_OK) ESP_LOGW(TAG,"Cellular unavailable: %s",esp_err_to_name(e));
    if (xTaskCreate(run,"r1_worker",12288,NULL,3,&task)!=pdPASS) return ESP_ERR_NO_MEM;
    atomic_store(&started,true);
    return ESP_OK;
}

esp_err_t erp_worker_activate(void)
{
    if (!atomic_load(&started) || !task || atomic_exchange(&activated,true)) return ESP_ERR_INVALID_STATE;
    xTaskNotifyGive(task);
    return ESP_OK;
}
