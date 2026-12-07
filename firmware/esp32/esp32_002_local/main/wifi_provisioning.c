/* One local provisioning owner. Device-local AP access key is independent of
 * candidate Wi-Fi/server configuration; no second business credential store. */
#include "wifi_provisioning.h"
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include "cJSON.h"
#include "adh_local.h"
#include "config_store.h"
#include "erp_worker.h"
#include "esp_mac.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "led_status.h"
#include "ml307_at.h"
#include "network_manager.h"
#include "provision_ap_key.h"
#include "provision_button.h"
#include "provision_portal.h"
#include "runtime_random.h"
#include "server_session.h"
#include "wifi_link.h"
#if CONFIG_CAB_R1_WSS
#include "r1_link.h"
#endif
#if CONFIG_CAB_ETHERNET_W5500
#include "ethernet_link.h"
#endif
#if CONFIG_CAB_LOCAL_CONTROL_LAB
#include "local_http.h"
#endif
#define WINDOW_MS 600000LL
#define QUIESCE_MS 30000LL
#define AP_IP "192.168.4.1"
typedef enum { ENTER, VERIFY, RESCAN, CANCEL, PREVERIFY } action_t;
typedef struct { action_t action; config_setup_candidate_t candidate; } command_t;
static struct {
    SemaphoreHandle_t mutex, startup;
    QueueHandle_t commands;
    atomic_bool active, activated, frozen;
    bool controller_started, bus_held, paused, had_credentials, wifi_touched, lease_held;
    uint32_t startup_revision, operation, committed_revision;
    int64_t next_adh_probe_ms;
    bool adh_sampled;
    esp_err_t startup_error;
    config_setup_snapshot_t saved;
    wifi_setup_network_t networks[32]; size_t network_count;
    server_provision_result_t probe;
    provision_check_t wifi;
    const char *state, *error;
    int64_t deadline;
    char ssid[32], password[PROVISION_AP_KEY_PASSWORD_CAPACITY], csrf[65];
} setup;
static void wipe(void *p, size_t n) { volatile unsigned char *v=p; while(n--) *v++=0; }
static int64_t now_ms(void) { return esp_timer_get_time()/1000; }
static void lock(void) { xSemaphoreTake(setup.mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(setup.mutex); }
static void state(const char *name, const char *error) { lock();setup.state=name;setup.error=error;unlock(); }
static void candidate_status(const char *name, const char *error, provision_check_t wifi,
                             const server_provision_result_t *probe)
{
    lock();setup.state=name;setup.error=error;setup.wifi=wifi;setup.probe=*probe;unlock();
}
static void scan_networks(void)
{
    wifi_setup_network_t scanned[32];
    size_t count=0;
    (void)wifi_link_provision_scan(scanned, sizeof scanned/sizeof scanned[0], &count);
    lock();
    if(count)memcpy(setup.networks,scanned,count*sizeof scanned[0]);
    setup.network_count=count;
    unlock();
}
bool wifi_provisioning_active(void) { return atomic_load(&setup.active); }
static const char *check(provision_check_t value)
{
    static const char *const labels[]={"not_run","pending","pass","fail"};
    return value>=PROVISION_CHECK_NOT_RUN&&value<=PROVISION_CHECK_FAIL?labels[value]:"not_run";
}
static const char *layer(provision_error_layer_t value)
{
    switch(value) {
    case PROVISION_ERROR_NONE:return "none";
    case PROVISION_ERROR_INPUT:return "input";
    case PROVISION_ERROR_IDENTITY_MISSING:return "identity_missing";
    case PROVISION_ERROR_WIFI_EPOCH:return "wifi_epoch_changed";
    case PROVISION_ERROR_TIME_UNAVAILABLE:return "time_unavailable";
    case PROVISION_ERROR_DNS:return "dns";
    case PROVISION_ERROR_TLS_NOT_VERIFIED:return "tls_not_verified";
    case PROVISION_ERROR_TLS_CERTIFICATE:return "tls_certificate_or_hostname";
    case PROVISION_ERROR_HTTP:return "http";
    case PROVISION_ERROR_AUTH:return "device_auth_or_identity_binding";
    case PROVISION_ERROR_BOOTSTRAP:return "bootstrap";
    case PROVISION_ERROR_READY:return "ready";
    case PROVISION_ERROR_RANDOM:return "entropy";
    default:return "unknown";
    }
}
static esp_err_t json_finish(cJSON *object, char *out, size_t capacity)
{
    if (!object) return ESP_ERR_NO_MEM;
    bool good=cJSON_PrintPreallocated(object,out,(int)capacity,false);cJSON_Delete(object);
    return good?ESP_OK:ESP_ERR_INVALID_SIZE;
}
static esp_err_t status_json(void *context, char *out, size_t capacity)
{
    (void)context;adh_local_status_t adh={0};ml307_status_t cell={0};
    adh_local_status(&adh);ml307_at_status(&cell);
    lock();cJSON *o=cJSON_CreateObject();
    if(o) {
        cJSON_AddNumberToObject(o,"revision",setup.saved.revision);
        cJSON_AddNumberToObject(o,"operation",setup.operation);
        cJSON_AddNumberToObject(o,"committed_revision",setup.committed_revision);
        cJSON *hardware=cJSON_AddObjectToObject(o,"hardware");
        if(hardware) {
            cJSON *a=cJSON_AddObjectToObject(hardware,"adh");
            if(a) {
                cJSON_AddBoolToObject(a,"sampled",setup.adh_sampled);
                cJSON_AddBoolToObject(a,"online",setup.adh_sampled&&adh.online);
                cJSON_AddBoolToObject(a,"qualified",setup.adh_sampled&&adh.qualified);
                if(setup.adh_sampled&&adh.online) {
                    cJSON_AddNumberToObject(a,"fw_version",adh.fw_version);
                    cJSON_AddNumberToObject(a,"capability",adh.capability);
                    cJSON_AddNumberToObject(a,"model_code",adh.model_code);
                }
            }
            cJSON *m=cJSON_AddObjectToObject(hardware,"cellular");
            if(m) {
                cJSON_AddNumberToObject(m,"state",cell.state);
                cJSON_AddNumberToObject(m,"pdp_state",cell.pdp_state);
                cJSON_AddBoolToObject(m,"registered",cell.registered);
                cJSON_AddBoolToObject(m,"attached",cell.attached);
                if(cell.state!=ML307_DISABLED&&cell.rssi<=31) cJSON_AddNumberToObject(m,"csq",cell.rssi);
                else cJSON_AddNullToObject(m,"csq");
                if(cell.pdp_state==ML307_PDP_READY) {
                    cJSON_AddStringToObject(m,"ipv4",cell.ipv4);
                    cJSON_AddStringToObject(m,"ipv6",cell.ipv6);
                }
            }
        }
        cJSON_AddBoolToObject(o,"identity_ready",setup.saved.identity_ready);
        cJSON_AddStringToObject(o,"device_id",setup.saved.device_id);
        cJSON_AddStringToObject(o,"model",setup.saved.model);
        cJSON_AddStringToObject(o,"hw_rev",setup.saved.hw_rev);
        cJSON_AddStringToObject(o,"origin",setup.saved.values.origin);
        cJSON_AddStringToObject(o,"site",setup.saved.values.site);
        cJSON_AddStringToObject(o,"state",setup.state?setup.state:"idle");
        cJSON_AddStringToObject(o,"error",setup.error?setup.error:"");
        cJSON_AddBoolToObject(o,"reboot_required",atomic_load(&setup.frozen));
        cJSON *c=cJSON_AddObjectToObject(o,"checks");
        if(c) {
            cJSON_AddStringToObject(c,"wifi",check(setup.wifi));
            cJSON_AddStringToObject(c,"dns",check(setup.probe.dns));
            cJSON_AddStringToObject(c,"tls",check(setup.probe.tls));
            cJSON_AddStringToObject(c,"auth",check(setup.probe.auth));
            cJSON_AddStringToObject(c,"bootstrap",check(setup.probe.bootstrap));
            cJSON_AddStringToObject(c,"ready",check(setup.probe.ready));
#if CONFIG_CAB_R1_WSS
            cJSON_AddStringToObject(c,"mode","r1_wss");
            cJSON_AddStringToObject(c,"site_binding",setup.probe.auth==PROVISION_CHECK_PASS?"pass":"not_verified");
            cJSON_AddStringToObject(c,"error_layer",setup.probe.bootstrap==PROVISION_CHECK_FAIL&&
                setup.probe.layer==PROVISION_ERROR_NONE?"wss_handshake":layer(setup.probe.layer));
#else
            cJSON_AddStringToObject(c,"site_binding","not_tested_protocol_has_no_side_effect_free_probe");
            cJSON_AddStringToObject(c,"error_layer",layer(setup.probe.layer));
#endif
            cJSON_AddNumberToObject(c,"http_status",setup.probe.http_status);
            cJSON_AddBoolToObject(c,"last_candidate_observations_not_current_online",true);
        }
    }
    unlock();return json_finish(o,out,capacity);
}
static esp_err_t scan_json(void *context, char *out, size_t capacity)
{
    (void)context;lock();cJSON *o=cJSON_CreateObject(), *a=o?cJSON_AddArrayToObject(o,"networks"):NULL;
    if(a) for(size_t i=0;i<setup.network_count;i++) {
        cJSON *v=cJSON_CreateObject();if(!v) break;
        cJSON_AddStringToObject(v,"ssid",setup.networks[i].ssid);
        cJSON_AddNumberToObject(v,"rssi",setup.networks[i].rssi);
        cJSON_AddNumberToObject(v,"auth",setup.networks[i].auth);
        cJSON_AddItemToArray(a,v);
    }
    unlock();return json_finish(o,out,capacity);
}
static bool accepting(void)
{
    return atomic_load(&setup.activated)&&atomic_load(&setup.active)&&!atomic_load(&setup.frozen)&&
        now_ms()<setup.deadline&&setup.state&&(!strcmp(setup.state,"waiting")||!strcmp(setup.state,"failed")||!strcmp(setup.state,"verified"));
}
static esp_err_t enqueue(action_t action, const config_setup_candidate_t *candidate)
{
    command_t command={.action=action};if(candidate)command.candidate=*candidate;
    lock();bool allowed=accepting()&&((action!=VERIFY&&action!=PREVERIFY)||setup.saved.identity_ready);
    if(allowed) allowed=xQueueSend(setup.commands,&command,0)==pdTRUE;
    if(allowed) {
        setup.operation++;setup.state="queued";setup.error="";
        if(action==VERIFY||action==PREVERIFY) {
            memset(&setup.probe,0,sizeof setup.probe);setup.wifi=PROVISION_CHECK_NOT_RUN;
        }
    }
    unlock();wipe(&command,sizeof command);return allowed?ESP_OK:ESP_ERR_INVALID_STATE;
}
static esp_err_t submit(void *c,const config_setup_candidate_t *v) { (void)c;return v?enqueue(VERIFY,v):ESP_ERR_INVALID_ARG; }
static esp_err_t preverify(void *c,const config_setup_candidate_t *v) { (void)c;return v?enqueue(PREVERIFY,v):ESP_ERR_INVALID_ARG; }
static esp_err_t cancel(void *c) { (void)c;return enqueue(CANCEL,NULL); }
static esp_err_t rescan(void *c) { (void)c;return enqueue(RESCAN,NULL); }
static const provision_portal_ops_t portal_ops={.status=status_json,.scan=scan_json,.submit=submit,.cancel=cancel,.rescan=rescan,.preverify=preverify};
static esp_err_t ap_close(void)
{
    esp_err_t e=provision_portal_stop();
    return e==ESP_OK&&setup.wifi_touched?wifi_link_provision_ap_stop():e;
}
static esp_err_t ap_open(void)
{
    esp_err_t e=wifi_link_provision_ap_start(setup.ssid,setup.password);
    if(e==ESP_OK)e=provision_portal_start(AP_IP,setup.csrf,&portal_ops);
    if(e!=ESP_OK)(void)wifi_link_provision_ap_stop();
    return e;
}
static void local_http_resume(void)
{
#if CONFIG_CAB_LOCAL_CONTROL_LAB
    if(atomic_load(&setup.activated)&&config_store_private_lab_enabled()) {
        char token[65]={0};size_t n=sizeof token;
        if(config_store_get_str("local_cfg","token",token,&n)==ESP_OK&&local_http_start(token)==ESP_OK)
            wifi_link_publish_http();
        wipe(token,sizeof token);
    }
#endif
}
/* On uncertain persistence or changed CAS revision no old live consumer may
 * resume. Stop exposure at the deadline but retain the control gate until reset. */
static void window_leave(void)
{
    /* Physical console CAS is independently authorized, but it must not make
     * restoration read a different revision while old ERP consumers survive. */
    if(setup.lease_held&&config_store_revision()!=setup.startup_revision)atomic_store(&setup.frozen,true);
    if(ap_close()!=ESP_OK) atomic_store(&setup.frozen,true);
    if(!atomic_load(&setup.frozen)&&setup.wifi_touched) {
        if(wifi_link_provision_restore(setup.had_credentials)!=ESP_OK)atomic_store(&setup.frozen,true);
        else setup.wifi_touched=false;
    }
    if(!atomic_load(&setup.frozen)) {
        network_manager_invalidate();
        if(setup.bus_held) {adh_local_maintenance_release();setup.bus_held=false;}
        if(setup.paused) {erp_worker_request_quiesce(false);setup.paused=false;}
        local_http_resume();led_status_set_provisioning_state(LED_PROVISION_OFF);
        /* External console CAS remains excluded until all restored consumers
         * again share the startup revision and all temporary services are off. */
        if(setup.lease_held){config_store_setup_end();setup.lease_held=false;}
        state("idle","");
    } else {state("reboot_required","configuration_or_radio_outcome_uncertain");led_status_set_provisioning_state(LED_PROVISION_FAIL);}
    atomic_store(&setup.active,false);
    wipe(setup.password,sizeof setup.password);wipe(setup.csrf,sizeof setup.csrf);
    lock();wipe(&setup.saved,sizeof setup.saved);unlock();
}
static esp_err_t credentials(void)
{
    uint8_t random[32]={0},mac[6];
    wipe(setup.password,sizeof setup.password);wipe(setup.csrf,sizeof setup.csrf);
    wipe(setup.ssid,sizeof setup.ssid);
    /* CSRF stays fresh per window; only the independent AP access key persists. */
    esp_err_t e=runtime_random_fill(random,sizeof random);
    if(e==ESP_OK)e=esp_read_mac(mac,ESP_MAC_WIFI_STA);
    if(e==ESP_OK)e=provision_ap_key_load_or_create(setup.password,sizeof setup.password);
    if(e==ESP_OK) {
        static const char hex[]="0123456789abcdef";
        for(unsigned i=0;i<32;i++){setup.csrf[2*i]=hex[random[i]>>4];setup.csrf[2*i+1]=hex[random[i]&15];}
        setup.csrf[64]=0;
        snprintf(setup.ssid,sizeof setup.ssid,"ADH-Setup-%02X%02X%02X",mac[3],mac[4],mac[5]);
    } else {wipe(setup.password,sizeof setup.password);wipe(setup.csrf,sizeof setup.csrf);}
    wipe(random,sizeof random);return e;
}
/* Provisioning owner holds the existing ADH maintenance lease. */
static void sample_adh(void)
{
    setup.next_adh_probe_ms=now_ms()+3000;
    if(!setup.bus_held)return;
    adh_local_maintenance_probe();
    lock();setup.adh_sampled=true;unlock();
}
static esp_err_t window_enter(void)
{
    if(atomic_load(&setup.frozen))return ESP_ERR_INVALID_STATE;
    esp_err_t e=ESP_OK;
    state("quiescing","");erp_worker_request_quiesce(true);setup.paused=true;
    int64_t until=now_ms()+QUIESCE_MS;
    while(!erp_worker_is_quiescent()&&now_ms()<until)vTaskDelay(pdMS_TO_TICKS(20));
    if(!erp_worker_is_quiescent()){e=ESP_ERR_TIMEOUT;goto fail;}
#if CONFIG_CAB_LOCAL_CONTROL_LAB
    e=local_http_stop();if(e!=ESP_OK)goto fail;
#endif
    if(setup.controller_started) {
        do {e=adh_local_maintenance_acquire();if(e==ESP_OK)break;vTaskDelay(pdMS_TO_TICKS(20));} while(now_ms()<until);
        if(e!=ESP_OK)goto fail;
        setup.bus_held=true;
    }
    /* Bind the window to the actual startup consumers, NOT a later console
     * update. Lease excludes external CAS throughout validation and restoration. */
    e=config_store_setup_begin(setup.startup_revision);
    if(e!=ESP_OK){atomic_store(&setup.frozen,true);goto fail;}
    setup.lease_held=true;
    config_setup_snapshot_t saved={0};
    e=config_store_setup_snapshot(&saved);
    if(e!=ESP_OK||saved.revision!=setup.startup_revision){
        wipe(&saved,sizeof saved);atomic_store(&setup.frozen,true);e=ESP_ERR_INVALID_STATE;goto fail;
    }
    lock();setup.saved=saved;unlock();wipe(&saved,sizeof saved);
    setup.had_credentials=setup.saved.wifi_state==CONFIG_WIFI_CONFIGURED;
    network_manager_invalidate();
    e=credentials();if(e!=ESP_OK)goto fail;
    setup.wifi_touched=true; /* Failed prepare may already own partial state. */
    e=wifi_link_provision_prepare();if(e!=ESP_OK)goto fail;
    /* A scan failure still permits explicit hidden/manual SSID input. */
    scan_networks();
    lock();
    memset(&setup.probe,0,sizeof setup.probe);setup.wifi=PROVISION_CHECK_NOT_RUN;
    setup.operation=0;setup.committed_revision=0;setup.adh_sampled=false;
    unlock();
    sample_adh();
    lock();
    setup.deadline=now_ms()+WINDOW_MS;
    setup.state="waiting";setup.error=setup.saved.identity_ready?"":"identity_missing_preprovision_v1_identity_locally";
    unlock();
    e=ap_open();if(e!=ESP_OK)goto fail;
    atomic_store(&setup.active,true);led_status_set_provisioning_state(LED_PROVISION_WAIT);
#if CONFIG_CAB_SETUP_SERIAL_CREDENTIALS
    /* Prototype-only physical UART handoff, ONCE/window. The device-local key
     * persists, but never enters ESP_LOG, journal or HTTP. Do not host-log it. */
    printf("\nSETUP FIXED SSID=%s WPA2=%s URL=http://" AP_IP "/ WINDOW=600s\n",setup.ssid,setup.password);
#endif
    return ESP_OK;
fail:
    /* Even failed prepare may have partly changed radio ownership; restoration
     * is safe only using the same valid immutable configuration revision. */
    window_leave();return e;
}
static bool clock_available(void)
{
    if(time(NULL)>=1735689600)return true;
    esp_sntp_config_t config=ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
    esp_err_t e=esp_netif_sntp_init(&config);
    if(e!=ESP_OK&&e!=ESP_ERR_INVALID_STATE)return false;
    (void)esp_netif_sntp_start();
    (void)esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000));
    return time(NULL)>=1735689600;
}
static const char *wifi_error(wifi_setup_failure_t failure)
{
    switch(failure) {
    case WIFI_SETUP_AUTH_FAILED:return "wifi_authentication_failed";
    case WIFI_SETUP_NO_AP:return "wifi_ap_not_found";
    case WIFI_SETUP_ASSOC_TIMEOUT:return "wifi_association_timeout";
    case WIFI_SETUP_DHCP_TIMEOUT:return "wifi_dhcp_timeout";
    default:return "wifi_driver_error";
    }
}
#if CONFIG_CAB_R1_WSS
static esp_err_t probe_wss(const config_setup_candidate_t *candidate, uint32_t epoch,
                           server_provision_result_t *probe)
{
    if(!setup.saved.identity_ready){probe->layer=PROVISION_ERROR_IDENTITY_MISSING;return ESP_ERR_INVALID_STATE;}
    r1_credentials_t cred={.origin=candidate->origin,.access_key=candidate->access_key};
    memcpy(cred.device,setup.saved.device_id,sizeof cred.device);
    memcpy(cred.model,setup.saved.model,sizeof cred.model);
    memcpy(cred.hardware,setup.saved.hw_rev,sizeof cred.hardware);
    memcpy(cred.site,candidate->site,sizeof cred.site);
    if(!r1_link_random_id(cred.boot)) {
        wipe(&cred,sizeof cred);probe->layer=PROVISION_ERROR_RANDOM;return ESP_FAIL;
    }
    r1_link_t *link=NULL;
    /* HELLO / authenticated site binding / SYNC on the candidate STA only.
     * No pending receipt is exposed, READY is never sent, and no command
     * delivery, active-session state, or legacy HTTPS application is touched. */
    esp_err_t e=r1_link_open(NETWORK_WIFI,epoch,&cred,"",&link);
    if(e==ESP_OK&&(!link||r1_link_generation(link)!=epoch))e=ESP_ERR_INVALID_STATE;
    r1_link_close(&link);
    wipe(&cred,sizeof cred);
    if(e==ESP_OK) {
        probe->dns=probe->tls=probe->auth=probe->bootstrap=PROVISION_CHECK_PASS;
        probe->ready=PROVISION_CHECK_NOT_RUN;
    } else {
        /* The API reports composite failure. Do not invent a failed DNS,
         * TLS or authentication sub-stage, or claim that it passed. */
        probe->bootstrap=PROVISION_CHECK_FAIL;
    }
    return e;
}
#endif
static void candidate_run(config_setup_candidate_t *candidate, bool persist)
{
    const char *failure="candidate_invalid";
    server_provision_result_t probe={0};
    provision_check_t wifi=PROVISION_CHECK_NOT_RUN;
    esp_err_t e;
#if CONFIG_CAB_R1_WSS
    bool station=false;
#else
    e=ap_close();
    if(e!=ESP_OK){atomic_store(&setup.frozen,true);failure="portal_stop_failed";goto failed;}
#endif
    wifi=PROVISION_CHECK_PENDING;
    candidate_status("candidate_connecting","",wifi,&probe);
    led_status_set_provisioning_state(LED_PROVISION_TEST);
    wifi_setup_result_t result={0};
    e=wifi_link_provision_candidate(candidate->ssid,candidate->password,30000,&result);
    if(e!=ESP_OK||!result.associated||!result.dhcp||!result.epoch) {
        wifi=PROVISION_CHECK_FAIL;failure=wifi_error(result.failure);goto failed;
    }
    wifi=PROVISION_CHECK_PASS;
#if CONFIG_CAB_R1_WSS
    station=true;
#endif
    candidate_status("candidate_connecting","",wifi,&probe);
    if(!clock_available()){probe.layer=PROVISION_ERROR_TIME_UNAVAILABLE;failure="time_unavailable_tls_not_verified";goto failed;}
#if CONFIG_CAB_R1_WSS
    if(wifi_link_session()!=result.epoch||now_ms()>=setup.deadline) {
        probe.layer=PROVISION_ERROR_WIFI_EPOCH;failure="candidate_epoch_or_window_expired";goto failed;
    }
    e=probe_wss(candidate,result.epoch,&probe);
    if(e!=ESP_OK){failure="wss_validation_failed_see_checks";goto failed;}
#else
    e=server_session_provision_probe(candidate->origin,candidate->site,candidate->access_key,result.epoch,&probe);
    if(e!=ESP_OK||probe.dns!=PROVISION_CHECK_PASS||probe.tls!=PROVISION_CHECK_PASS||
       probe.auth!=PROVISION_CHECK_PASS||probe.bootstrap!=PROVISION_CHECK_PASS||probe.ready!=PROVISION_CHECK_PASS) {
        failure="server_validation_failed_see_layered_checks";goto failed;
    }
#endif
    if(!wifi_link_has_ip()||wifi_link_session()!=result.epoch||now_ms()>=setup.deadline) {
        failure="candidate_epoch_or_window_expired";goto failed;
    }
    bool pending=false;e=erp_worker_pending_receipt(&pending);
    if(e!=ESP_OK){failure="receipt_storage_unavailable";goto failed;}
    if(pending&&(strcmp(candidate->origin,setup.saved.values.origin)||strcmp(candidate->site,setup.saved.values.site))) {
        failure="old_target_has_pending_receipt_cancel_and_resolve_on_old_target";goto failed;
    }
    /* Receipt access can wait for storage; its successful return is not fresh
     * link/window evidence. Recheck immediately at the durable CAS boundary. */
    if(!wifi_link_has_ip()||wifi_link_session()!=result.epoch||now_ms()>=setup.deadline) {
        failure="candidate_epoch_or_window_expired_before_commit";goto failed;
    }
    if(!persist) {
#if CONFIG_CAB_R1_WSS
        e=wifi_link_provision_candidate_end();station=false;
        if(e!=ESP_OK){failure="candidate_uplink_cleanup_unconfirmed";goto failed;}
#endif
        wipe(candidate,sizeof *candidate);
        candidate_status("verified","",wifi,&probe);
#if !CONFIG_CAB_R1_WSS
        if(ap_open()!=ESP_OK){window_leave();return;}
#endif
        led_status_set_provisioning_state(LED_PROVISION_WAIT);
        return;
    }
    candidate_status("committing","",wifi,&probe);uint32_t revision=0;
    e=config_store_setup_commit(setup.saved.revision,candidate,&revision);
    if(e!=ESP_OK) {
        if(config_store_revision()!=setup.saved.revision)atomic_store(&setup.frozen,true);
        failure=atomic_load(&setup.frozen)?"commit_uncertain_or_revision_changed_reboot_required":"commit_rejected";goto failed;
    }
    /* Durable success is acknowledged only locally after ALL real evidence.
     * Restart while still holding maintenance; no live mixed revision. */
    wipe(candidate,sizeof *candidate);
    lock();setup.committed_revision=revision;setup.state="saved_rebooting";setup.error="";unlock();
    led_status_set_provisioning_state(LED_PROVISION_SUCCESS);
    /* Terminal status is read-only, bounded by the existing setup deadline. */
    int64_t observe_until=now_ms()+15000;
    if(observe_until>setup.deadline)observe_until=setup.deadline;
#if CONFIG_CAB_R1_WSS
    (void)wifi_link_provision_candidate_end();
    while(now_ms()<observe_until)vTaskDelay(pdMS_TO_TICKS(100));
#else
    if(observe_until>now_ms()&&ap_open()==ESP_OK) {
        while(now_ms()<observe_until)vTaskDelay(pdMS_TO_TICKS(100));
    }
#endif
    (void)ap_close();vTaskDelay(pdMS_TO_TICKS(2200));
    lock();wipe(&setup.saved,sizeof setup.saved);unlock();
    wipe(setup.password,sizeof setup.password);wipe(setup.csrf,sizeof setup.csrf);
    esp_restart();return;
failed:
#if CONFIG_CAB_R1_WSS
    /* Retire only the transient STA. Keep AP, HTTP/DNS, lease, deadline and CSRF
     * unchanged, including if STA cleanup could not be confirmed. */
    if(station)(void)wifi_link_provision_candidate_end();
#endif
    wipe(candidate,sizeof *candidate);candidate_status("failed",failure,wifi,&probe);
    led_status_set_provisioning_state(LED_PROVISION_FAIL);
    if(now_ms()>=setup.deadline)window_leave();
#if !CONFIG_CAB_R1_WSS
    else if(ap_close()!=ESP_OK||ap_open()!=ESP_OK)window_leave();
#endif
}
static void candidate_verify(config_setup_candidate_t *candidate) { candidate_run(candidate,true); }
static void physical_press(void *context)
{
    (void)context;
    if(!atomic_load(&setup.activated)||atomic_load(&setup.active)||atomic_load(&setup.frozen))return;
    command_t command={.action=ENTER};(void)xQueueSend(setup.commands,&command,0);
}
static void owner(void *unused)
{
    (void)unused;config_setup_snapshot_t boot={0};
    setup.startup_error=config_store_setup_snapshot(&boot);
    if(setup.startup_error==ESP_OK&&boot.revision!=setup.startup_revision)
        setup.startup_error=ESP_ERR_INVALID_STATE;
    bool needs_wifi=boot.wifi_state==CONFIG_WIFI_ABSENT;
#if CONFIG_CAB_ETHERNET_W5500 && CONFIG_CAB_ERP_GATEWAY
    /* A genuinely configured wired-only gateway need not enter WiFi maintenance.
     * Identity alone is insufficient: first setup must remain reachable when
     * the server credentials are absent. Physical admission is unchanged. */
    if(boot.identity_ready&&boot.values.origin[0]&&boot.values.site[0]&&boot.values.access_key[0]) {
#if CONFIG_CAB_ETHERNET_CELLULAR_ONLY
        /* Either field uplink may acquire its IP after startup. */
        needs_wifi=false;
#else
        if(ethernet_link_has_ip())needs_wifi=false;
#endif
    }
#endif
    wipe(&boot,sizeof boot);
    if(setup.startup_error==ESP_OK&&needs_wifi)setup.startup_error=window_enter();
    xSemaphoreGive(setup.startup);
    for(;;) {
        command_t command={0};
        bool received=xQueueReceive(setup.commands,&command,pdMS_TO_TICKS(100))==pdTRUE;
        if(atomic_load(&setup.active)&&now_ms()>=setup.deadline){window_leave();wipe(&command,sizeof command);continue;}
        if(!received){if(atomic_load(&setup.active)&&now_ms()>=setup.next_adh_probe_ms)sample_adh();continue;}
        if(command.action==ENTER&&!atomic_load(&setup.active)) {
            if(window_enter()!=ESP_OK)led_status_set_provisioning_state(LED_PROVISION_FAIL);
        } else if(atomic_load(&setup.active)) {
            /* Let HTTP 202 flush before cancel, or before RF channel movement
             * during APSTA association/scan (the AP interface remains alive). */
            vTaskDelay(pdMS_TO_TICKS(200));
            if(command.action==VERIFY)candidate_verify(&command.candidate);
            else if(command.action==PREVERIFY)candidate_run(&command.candidate,false);
            else if(command.action==CANCEL)window_leave();
            else if(command.action==RESCAN) {
                state("scanning","");
#if CONFIG_CAB_R1_WSS
                scan_networks();state("waiting","");
                if(now_ms()>=setup.deadline)window_leave();
#else
                if(ap_close()!=ESP_OK){atomic_store(&setup.frozen,true);window_leave();}
                else {scan_networks();state("waiting","");
                    if(now_ms()>=setup.deadline||ap_open()!=ESP_OK)window_leave();}
#endif
            }
        }
        wipe(&command,sizeof command);
    }
}
esp_err_t wifi_provisioning_start(bool controller_started, uint32_t startup_revision)
{
    if(setup.commands||!startup_revision)return ESP_ERR_INVALID_STATE;
    setup.startup_revision=startup_revision;
    setup.controller_started=controller_started;setup.state="idle";setup.error="";
    setup.mutex=xSemaphoreCreateMutex();setup.startup=xSemaphoreCreateBinary();
    setup.commands=xQueueCreate(1,sizeof(command_t));
    if(!setup.mutex||!setup.startup||!setup.commands)goto allocation_failed;
    if(xTaskCreate(owner,"wifi_setup",16384,NULL,3,NULL)!=pdPASS)goto allocation_failed;
    if(xSemaphoreTake(setup.startup,pdMS_TO_TICKS(15000))!=pdTRUE)return ESP_ERR_TIMEOUT;
    return setup.startup_error;
allocation_failed:
    if(setup.commands)vQueueDelete(setup.commands);
    if(setup.startup)vSemaphoreDelete(setup.startup);
    if(setup.mutex)vSemaphoreDelete(setup.mutex);
    setup.commands=NULL;setup.startup=NULL;setup.mutex=NULL;
    return ESP_ERR_NO_MEM;
}
void wifi_provisioning_activate(void)
{
    if(!setup.commands||setup.startup_error!=ESP_OK)return;
    atomic_store(&setup.activated,true);
    /* Unsupported/unconfirmed hardware mapping is intentionally not guessed. */
    (void)provision_button_start(physical_press,NULL);
}
