/* Real production controller included unchanged. NOT an RTOS/radio integration test. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "controller_boundary.h"
static time_t fixture_time(time_t *out);
#define time fixture_time
#include "wifi_provisioning.c"
#undef time

struct fake_sem { int count; };
struct fake_queue { size_t size; bool full; unsigned char bytes[2048]; };
static int allocations, alloc_attempt, alloc_fail, task_fail, task_calls;
static int64_t ms;
static time_t utc;
static char trace[65536];
static config_setup_snapshot_t snapshot;
static esp_err_t snapshot_error, commit_error, receipt_error;
static uint32_t revision, epoch;
static int commits, probes, sntps, button_calls, restores, portal_starts;
static bool pending, ip, paused, held, restored_credentials, drift_epoch, expire_probe, sntp_sets_clock;
static int owner_identity=1, maintenance_owner;
static esp_err_t restore_error;
static unsigned receipt_delay;
static bool receipt_drift;
static unsigned quiescent_at;
static esp_err_t prepare_error, portal_error, random_error, candidate_error, close_error, key_error, mac_error;
static unsigned random_calls, key_calls, key_size;
static wifi_setup_result_t wifi_result;
static server_provision_result_t probe_result;
static char first_password[PROVISION_AP_KEY_PASSWORD_CAPACITY],first_csrf[65];
static jmp_buf escape;
static bool owner_running;
static int inject_action;
/* ConfigStore is a boundary fake here. Its actual locking/flash implementation
 * is exercised separately by test_config_store.py, not by this controller test. */
static bool lease, private_lab, attack_restore, attack_revision_check;
static int lease_owner, begins, ends, snapshots, patch_attempts, patch_writes;
static esp_err_t begin_error;
static unsigned scan_delay;
static esp_err_t external_patch(void);
static void event(const char *s) { assert(strlen(trace)+strlen(s)+2<sizeof trace);strcat(trace,s);strcat(trace," "); }
static bool before(const char *a,const char *b) { const char *x=strstr(trace,a),*y=strstr(trace,b);return x&&y&&x<y; }
static void *allocate(size_t n) { if(++alloc_attempt==alloc_fail)return NULL;void *p=calloc(1,n);assert(p);allocations++;return p; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { SemaphoreHandle_t s=allocate(sizeof *s);if(s)s->count=1;return s; }
SemaphoreHandle_t xSemaphoreCreateBinary(void) { return allocate(sizeof(struct fake_sem)); }
int xSemaphoreTake(SemaphoreHandle_t s,unsigned ticks) { (void)ticks;assert(s);if(!s->count)return pdFALSE;s->count--;return pdTRUE; }
int xSemaphoreGive(SemaphoreHandle_t s) { assert(s);s->count++;return pdTRUE; }
void vSemaphoreDelete(SemaphoreHandle_t s) { if(s){allocations--;free(s);} }
QueueHandle_t xQueueCreate(unsigned n,size_t size) { assert(n==1&&size<2048);QueueHandle_t q=allocate(sizeof *q);if(q)q->size=size;return q; }
int xQueueSend(QueueHandle_t q,const void *p,unsigned ticks) { (void)ticks;assert(q);if(q->full)return pdFALSE;memcpy(q->bytes,p,q->size);q->full=true;event("enqueue");return pdTRUE; }
int xQueueReceive(QueueHandle_t q,void *p,unsigned ticks) { (void)ticks;if(owner_running&&inject_action&&!q->full){int action=inject_action;inject_action=0;wifi_provisioning_activate();if(action==3){assert(rescan(NULL)==ESP_OK);scan_delay=WINDOW_MS;}else assert(submit(NULL,&snapshot.values)==ESP_OK);if(action==2)ms=setup.deadline;}if(q->full){memcpy(p,q->bytes,q->size);q->full=false;return pdTRUE;}if(owner_running)longjmp(escape,2);return pdFALSE; }
void vQueueDelete(QueueHandle_t q) { if(q){allocations--;free(q);} }
int xTaskCreate(void (*fn)(void *),const char *name,unsigned stack,void *arg,unsigned priority,TaskHandle_t *out) { (void)fn;(void)name;(void)stack;(void)arg;(void)priority;task_calls++;if(out)*out=(void *)1;return task_fail?pdFALSE:pdPASS; }
void vTaskDelete(TaskHandle_t t) { (void)t; }
void vTaskDelay(unsigned ticks) { ms+=ticks;event("delay"); }
int64_t esp_timer_get_time(void) { return ms*1000; }
static time_t fixture_time(time_t *out) { if(out)*out=utc;return utc; }
esp_err_t esp_read_mac(uint8_t *m,int mode) { (void)mode;memset(m,0x12,6);return mac_error; }
void esp_restart(void) { event("restart");assert(paused&&held&&commits==1&&lease&&setup.lease_held&&!ends);assert(external_patch()==ESP_ERR_INVALID_STATE&&!patch_writes);longjmp(escape,1); }
esp_err_t runtime_random_fill(void *out,size_t n) { assert(n==32);event("random");memset(out,(int)(0xa0+(++random_calls%16)),n);return random_error; }
/* Only the helper boundary is fake here; its real NVS code has its own tests. */
esp_err_t provision_ap_key_load_or_create(char *out,size_t capacity) { assert(capacity>=PROVISION_AP_KEY_PASSWORD_CAPACITY);key_calls++;event("ap_key");memset(out,0,capacity);if(key_error!=ESP_OK)return key_error;if(key_size==32)strcpy(out,"0123456789abcdef0123456789abcdef");else {assert(key_size==63);memset(out,'p',key_size);out[key_size]=0;}return ESP_OK; }
void erp_worker_request_quiesce(bool value) { if(!value&&setup.lease_held){assert(lease);assert(external_patch()==ESP_ERR_INVALID_STATE);}paused=value;event(value?"quiesce":"unpause"); }
bool erp_worker_is_quiescent(void) { assert(paused);if(ms>=quiescent_at){event("boundary");return true;}return false; }
esp_err_t erp_worker_pending_receipt(bool *out) { event("receipt");ms+=receipt_delay;if(receipt_drift)epoch++;*out=pending;return receipt_error; }
esp_err_t adh_local_maintenance_acquire(void) { assert(paused&&ms>=quiescent_at);assert(!held);held=true;maintenance_owner=owner_identity;event("acquire");return ESP_OK; }
void adh_local_maintenance_probe(void) { assert(held&&maintenance_owner==owner_identity); }
void adh_local_status(adh_local_status_t *out) { *out=(adh_local_status_t){.online=true,.qualified=true,.fw_version=0x039f,.capability=0x0001}; }
void ml307_at_status(ml307_status_t *out) { *out=(ml307_status_t){.state=ML307_REGISTERED,.rssi=14,.pdp_state=ML307_PDP_READY,.registered=true,.attached=true};strcpy(out->ipv4,"10.64.12.8"); }
void adh_local_maintenance_release(void) { assert(held&&maintenance_owner==owner_identity);held=false;event("release"); }
void network_manager_invalidate(void) { event("invalidate"); }
void led_status_set_provisioning_state(led_provision_t v) { (void)v; }
esp_err_t provision_button_start(void (*fn)(void *),void *arg) { assert(fn==physical_press&&!arg);button_calls++;return ESP_OK; }
esp_err_t local_http_start(const char *token) { assert(!strcmp(token,"EXISTING_LOCAL_TOKEN")&&lease&&setup.lease_held);assert(external_patch()==ESP_ERR_INVALID_STATE);event("http_start");return ESP_OK; }
esp_err_t local_http_stop(void) { assert(ms>=quiescent_at&&paused);event("http_stop");return ESP_OK; }
esp_err_t config_store_setup_snapshot(config_setup_snapshot_t *out) { snapshots++;event("snapshot");*out=snapshot;return snapshot_error; }
esp_err_t config_store_setup_begin(uint32_t expected) { begins++;event("lease_begin");assert(held&&paused&&before("http_stop","acquire"));if(begin_error)return begin_error;if(lease||!revision||expected!=revision)return ESP_ERR_INVALID_STATE;lease=true;lease_owner=owner_identity;return ESP_OK; }
void config_store_setup_end(void) { assert(lease&&lease_owner==owner_identity&&!held&&!paused);event("lease_end");lease=false;ends++; }
esp_err_t config_store_setup_validate(const config_setup_candidate_t *c) { (void)c;assert(!"worker must not revalidate an HTTP-parsed candidate");return ESP_ERR_INVALID_STATE; }
esp_err_t config_store_setup_commit(uint32_t old,const config_setup_candidate_t *c,uint32_t *next) { assert(old==snapshot.revision&&c->ssid[0]);assert(held&&paused&&lease&&setup.lease_held&&lease_owner==owner_identity);commits++;event("commit");*next=revision+1;return commit_error; }
esp_err_t config_store_apply_patch(const char *token,uint32_t expected,const uint8_t *patch,size_t size,uint32_t *next) { (void)token;(void)patch;(void)size;patch_attempts++;if(lease||!revision||expected!=revision){event("patch_rejected");return ESP_ERR_INVALID_STATE;}patch_writes++;revision++;snapshot.revision=revision;strcpy(snapshot.values.origin,"https://console-B.example");strcpy(snapshot.values.site,"console-B");*next=revision;event("patch_written");return ESP_OK; }
static esp_err_t external_patch(void) { uint32_t next=0;return config_store_apply_patch("EXISTING_LOCAL_TOKEN",revision,NULL,0,&next); }
uint32_t config_store_revision(void) { uint32_t observed=revision;if(attack_revision_check){attack_revision_check=false;assert(lease);assert(external_patch()==ESP_ERR_INVALID_STATE);}return observed; }
bool config_store_private_lab_enabled(void) { return private_lab; }
esp_err_t config_store_get_str(const char *ns,const char *key,char *out,size_t *n) { assert(!strcmp(ns,"local_cfg")&&!strcmp(key,"token"));assert(lease&&setup.lease_held);assert(external_patch()==ESP_ERR_INVALID_STATE);const char *value="EXISTING_LOCAL_TOKEN";assert(*n>strlen(value));strcpy(out,value);return ESP_OK; }
esp_err_t wifi_link_provision_prepare(void) { assert(paused&&held);event("prepare");return prepare_error; }
esp_err_t wifi_link_provision_scan(wifi_setup_network_t *out,size_t cap,size_t *n) { assert(cap==32&&lease);event("scan");ms+=scan_delay;strcpy(out[0].ssid,"visible SSID");out[0].rssi=-45;*n=1;return ESP_OK; }
esp_err_t wifi_link_provision_ap_start(const char *ssid,const char *password) { assert(strstr(ssid,"ADH-Setup-")==ssid);event("ap_start");if(!portal_starts)strcpy(first_password,password);else assert(!strcmp(password,first_password));return ESP_OK; }
esp_err_t wifi_link_provision_ap_stop(void) { event("ap_stop");return ESP_OK; }
esp_err_t provision_portal_start(const char *address,const char *csrf,const provision_portal_ops_t *ops) { assert(!strcmp(address,AP_IP)&&ops==&portal_ops);event("portal_start");if(!portal_starts)strcpy(first_csrf,csrf);else assert(!strcmp(csrf,first_csrf));portal_starts++;return portal_error; }
esp_err_t provision_portal_stop(void) { event("portal_stop");return close_error; }
esp_err_t wifi_link_provision_candidate(const char *ssid,const char *password,uint32_t timeout,wifi_setup_result_t *out) { assert(ssid[0]&&password[0]&&timeout==30000);assert(before("portal_stop","ap_stop"));event("candidate");*out=wifi_result;return candidate_error; }
esp_err_t wifi_link_provision_restore(bool old) { event("restore");assert(lease&&setup.lease_held&&held&&paused);if(attack_restore){/* Model WiFi restore's separate SSID/password getters with a console CAS between them. */uint32_t ssid_revision=revision;char old_origin[128];strcpy(old_origin,snapshot.values.origin);assert(external_patch()==ESP_ERR_INVALID_STATE);uint32_t password_revision=revision;assert(ssid_revision==password_revision&&!strcmp(old_origin,snapshot.values.origin));event("restore_coherent");}restores++;restored_credentials=old;return restore_error; }
static bool wired_ready;
bool ethernet_link_has_ip(void) { return wired_ready; }
bool wifi_link_has_ip(void) { return ip; }
uint32_t wifi_link_session(void) { return epoch; }
void wifi_link_publish_http(void) { event("publish"); }
esp_err_t server_session_provision_probe(const char *o,const char *s,const char *key,uint32_t e,server_provision_result_t *out) { assert(o[0]&&s[0]&&key[0]&&e==wifi_result.epoch);event("probe");probes++;*out=probe_result;if(drift_epoch)epoch++;if(expire_probe)ms=setup.deadline;return ESP_OK; }
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *c) { (void)c;sntps++;event("sntp");return ESP_OK; }
esp_err_t esp_netif_sntp_start(void) { return ESP_OK; }
esp_err_t esp_netif_sntp_sync_wait(unsigned wait) { ms+=wait;if(sntp_sets_clock)utc=1800000000;return ESP_OK; }
static void clean(void) { if(setup.commands)vQueueDelete(setup.commands);if(setup.mutex)vSemaphoreDelete(setup.mutex);if(setup.startup)vSemaphoreDelete(setup.startup);assert(allocations==0);memset(&setup,0,sizeof setup); }
static void reset(void) {
    clean();wired_ready=false;ms=0;utc=1800000000;trace[0]=0;alloc_attempt=alloc_fail=task_fail=task_calls=0;
    snapshot_error=commit_error=receipt_error=prepare_error=portal_error=random_error=candidate_error=close_error=key_error=mac_error=ESP_OK;
    random_calls=key_calls=0;key_size=32;
    commits=probes=sntps=button_calls=restores=portal_starts=0;pending=paused=held=drift_epoch=expire_probe=owner_running=sntp_sets_clock=false;restore_error=0;receipt_delay=0;receipt_drift=false;inject_action=0;ip=true;quiescent_at=60;revision=7;epoch=9;
    snapshot=(config_setup_snapshot_t){.revision=7,.wifi_state=CONFIG_WIFI_CONFIGURED,.identity_ready=true};
    strcpy(snapshot.device_id,"device");strcpy(snapshot.model,"model");strcpy(snapshot.hw_rev,"r1");
    strcpy(snapshot.values.ssid,"old-network");strcpy(snapshot.values.password,"OLD_WIFI_SECRET");strcpy(snapshot.values.origin,"https://old.example");strcpy(snapshot.values.site,"site");strcpy(snapshot.values.access_key,"OLD_ACCESS_SECRET");
    wifi_result=(wifi_setup_result_t){.associated=true,.dhcp=true,.epoch=9};
    probe_result=(server_provision_result_t){.dns=PROVISION_CHECK_PASS,.tls=PROVISION_CHECK_PASS,.auth=PROVISION_CHECK_PASS,.bootstrap=PROVISION_CHECK_PASS,.ready=PROVISION_CHECK_PASS};
    lease=private_lab=attack_restore=attack_revision_check=false;lease_owner=begins=ends=snapshots=patch_attempts=patch_writes=0;begin_error=ESP_OK;scan_delay=0;
    setup.mutex=xSemaphoreCreateMutex();setup.startup=xSemaphoreCreateBinary();setup.commands=xQueueCreate(1,sizeof(command_t));setup.controller_started=true;setup.startup_revision=7;setup.state="idle";
}
static void enter(void) { assert(window_enter()==ESP_OK);assert(paused&&held&&setup.bus_held&&setup.paused&&lease&&setup.lease_held&&!ends);assert(before("quiesce","boundary")&&before("boundary","http_stop")&&before("http_stop","acquire")&&before("acquire","lease_begin")&&before("lease_begin","snapshot")&&before("snapshot","prepare")); }
static config_setup_candidate_t candidate(void) { config_setup_candidate_t c=snapshot.values;strcpy(c.ssid,"new-network");strcpy(c.password,"NEW_WIFI_SECRET");strcpy(c.access_key,"NEW_ACCESS_SECRET");return c; }
static void zeroed(const void *p,size_t n) { const unsigned char *s=p;while(n--)assert(*s++==0); }
static void rejected(config_setup_candidate_t *c) { candidate_verify(c);zeroed(c,sizeof *c);assert(!commits);assert(paused&&held);assert(portal_starts==2);assert(!strcmp(setup.state,"failed")); }
static void test_firstauto(void) {
    for(int mode=0;mode<4;mode++) {reset();snapshot.wifi_state=mode==0?CONFIG_WIFI_ABSENT:mode==1?CONFIG_WIFI_PARTIAL:CONFIG_WIFI_CONFIGURED;if(mode==3)snapshot_error=ESP_FAIL;
        owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;
        assert(wifi_provisioning_active()==(mode==0));assert(button_calls==0);
        if(mode==0)assert(portal_starts==1);else assert(portal_starts==0);
    }
#if CONFIG_CAB_ETHERNET_W5500 && CONFIG_CAB_ERP_GATEWAY
    reset();wired_ready=true;snapshot.wifi_state=CONFIG_WIFI_ABSENT;
    owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;
    assert(!setup.active&&!held&&!paused&&!portal_starts);
    wifi_provisioning_activate();physical_press(NULL);assert(setup.commands->full);
    owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;
    assert(setup.active&&held&&paused&&portal_starts==1); /* manual still works */
    for(int missing=0;missing<4;++missing) {
        reset();wired_ready=true;snapshot.wifi_state=CONFIG_WIFI_ABSENT;
        if(missing==0)snapshot.identity_ready=false;
        if(missing==1)snapshot.values.origin[0]=0;
        if(missing==2)snapshot.values.site[0]=0;
        if(missing==3)snapshot.values.access_key[0]=0;
        owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;
        assert(setup.active&&portal_starts==1); /* identity alone cannot skip setup */
    }
    puts("PASS wired-only boot admission: ready + saved server credentials; absent identity/credentials keep first setup; physical maintenance unchanged");
#elif CONFIG_CAB_ETHERNET_W5500
    reset();wired_ready=true;snapshot.wifi_state=CONFIG_WIFI_ABSENT;
    owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;
    assert(setup.active&&portal_starts==1); /* lab still needs WiFi, no ERP owner */
#endif
}
static void test_callback(void) {
    reset();enter();config_setup_candidate_t c=candidate();assert(submit(NULL,&c)==ESP_ERR_INVALID_STATE);
    wifi_provisioning_activate();assert(button_calls==1);trace[0]=0;assert(submit(NULL,&c)==ESP_OK);memset(&c,0,sizeof c);
    command_t queued;assert(xQueueReceive(setup.commands,&queued,0));assert(!strcmp(queued.candidate.password,"NEW_WIFI_SECRET"));assert(!strcmp(trace,"enqueue "));assert(!commits&&!probes);wipe(&queued,sizeof queued);
    state("waiting","");setup.saved.identity_ready=false;assert(submit(NULL,&snapshot.values)==ESP_ERR_INVALID_STATE);assert(submit(NULL,NULL)==ESP_ERR_INVALID_ARG);
    setup.saved.identity_ready=true;char out[4096];assert(status_json(NULL,out,sizeof out)==ESP_OK);/* Parse through real cJSON, never a regex surrogate. */
    cJSON *json=cJSON_Parse(out);assert(json);cJSON_Delete(json);
    assert(!strstr(out,"OLD_WIFI_SECRET")&&!strstr(out,"OLD_ACCESS_SECRET")&&!strstr(out,"NEW_ACCESS_SECRET")&&!strstr(out,setup.password)&&!strstr(out,setup.csrf));
    assert(scan_json(NULL,out,sizeof out)==ESP_OK);assert(strstr(out,"visible SSID"));assert(!strstr(out,"SECRET")&&!strstr(out,"localToken"));
    assert(status_json(NULL,out,8)==ESP_ERR_INVALID_SIZE);
}
static void test_validation(void) {
    for(int layer_index=0;layer_index<5;layer_index++)for(int nonpass=0;nonpass<4;nonpass++) { if(nonpass==PROVISION_CHECK_PASS)continue;reset();enter();
        provision_check_t *checks[]={&probe_result.dns,&probe_result.tls,&probe_result.auth,&probe_result.bootstrap,&probe_result.ready};*checks[layer_index]=(provision_check_t)nonpass;
        config_setup_candidate_t c=candidate();rejected(&c);assert(probes==1); }
    reset();enter();wifi_result.associated=false;config_setup_candidate_t c=candidate();rejected(&c);assert(!probes);
    reset();enter();wifi_result.dhcp=false;c=candidate();rejected(&c);assert(!probes);
    reset();enter();wifi_result.epoch=0;c=candidate();rejected(&c);assert(!probes);
    reset();enter();utc=0;c=candidate();rejected(&c);assert(sntps==1&&!probes);
    reset();enter();drift_epoch=true;c=candidate();rejected(&c);
    reset();enter();expire_probe=true;c=candidate();candidate_verify(&c);assert(!commits&&!held&&!paused&&restores==1);
    reset();enter();ip=false;c=candidate();rejected(&c);
}
static void test_receipt_and_commit(void) {
    static config_setup_candidate_t c;
    reset();enter();pending=true;c=candidate();strcpy(c.origin,"https://new.example");rejected(&c);assert(strstr(setup.error,"pending_receipt"));
    reset();enter();pending=true;c=candidate();strcpy(c.site,"other-site");rejected(&c);
    reset();enter();receipt_error=ESP_FAIL;c=candidate();rejected(&c);assert(strstr(setup.error,"storage"));
    reset();enter();commit_error=ESP_FAIL;revision=0;c=candidate();candidate_verify(&c);assert(commits==1&&atomic_load(&setup.frozen));window_leave();assert(held&&paused&&restores==0);
    reset();enter();commit_error=ESP_ERR_INVALID_STATE;revision=8;c=candidate();candidate_verify(&c);assert(atomic_load(&setup.frozen));window_leave();assert(held&&paused);
    reset();enter();pending=true;c=candidate();trace[0]=0;
    int jump=setjmp(escape);if(!jump)candidate_verify(&c);assert(jump==1);zeroed(&c,sizeof c);assert(commits==1&&held&&paused);assert(before("probe","commit"));const char *durable=strstr(trace,"commit ");assert(durable&&strstr(durable,"portal_stop ")<strstr(durable,"ap_stop ")&&strstr(durable,"ap_stop ")<strstr(durable,"restart "));assert(!strstr(trace,"release")&&!strstr(trace,"unpause"));
}
static void test_leave_and_failures(void) {
    for(int old=0;old<2;old++){reset();snapshot.wifi_state=old?CONFIG_WIFI_CONFIGURED:CONFIG_WIFI_ABSENT;enter();ms=setup.deadline;window_leave();assert(restores==1&&restored_credentials==(bool)old&&!held&&!paused&&!setup.active);zeroed(setup.password,sizeof setup.password);zeroed(setup.csrf,sizeof setup.csrf);assert(before("portal_stop","restore")&&before("restore","release")&&before("release","unpause"));}
    reset();quiescent_at=40000;assert(window_enter()==ESP_ERR_TIMEOUT);assert(!held&&!paused&&!strstr(trace,"http_stop")&&!strstr(trace,"acquire"));
    reset();random_error=ESP_FAIL;assert(window_enter()==ESP_FAIL);assert(!held&&!paused&&restores==0);
    reset();prepare_error=ESP_FAIL;assert(window_enter()==ESP_FAIL);assert(!held&&!paused&&restores==1);
    reset();portal_error=ESP_FAIL;assert(window_enter()==ESP_FAIL);assert(!held&&!paused&&restores==1);
    for(int fail=1;fail<=4;fail++){reset();clean();alloc_attempt=0;alloc_fail=fail<=3?fail:0;task_fail=fail==4;assert(wifi_provisioning_start(true,7)==ESP_ERR_NO_MEM);assert(!setup.commands&&!setup.startup&&!setup.mutex&&allocations==0);}
    reset();physical_press(NULL);assert(!setup.commands->full);wifi_provisioning_activate();physical_press(NULL);assert(setup.commands->full);
}
static void *json_oom(size_t n) { (void)n;return NULL; }
static void test_additional_boundaries(void) {
    reset();enter();revision=8;window_leave();assert(setup.frozen&&held&&paused&&!setup.active&&!restores);assert(!strstr(trace,"release")&&!strstr(trace,"unpause"));
    reset();enter();revision=0;window_leave();assert(setup.frozen&&held&&paused&&!restores);
    reset();enter();restore_error=ESP_FAIL;window_leave();assert(setup.frozen&&held&&paused);
    reset();enter();close_error=ESP_FAIL;window_leave();assert(setup.frozen&&held&&paused&&!restores);
    reset();enter();receipt_delay=WINDOW_MS;config_setup_candidate_t c=candidate();candidate_verify(&c);assert(!commits&&!held&&!paused&&!setup.active&&restores==1);
    reset();enter();receipt_drift=true;c=candidate();rejected(&c);assert(strstr(setup.error,"before_commit"));
    reset();enter();char out[4096];cJSON_Hooks hooks={.malloc_fn=json_oom,.free_fn=free};cJSON_InitHooks(&hooks);assert(status_json(NULL,out,sizeof out)==ESP_ERR_NO_MEM);assert(scan_json(NULL,out,sizeof out)==ESP_ERR_NO_MEM);cJSON_InitHooks(NULL);
    reset();enter();utc=0;sntp_sets_clock=true;probe_result.tls=PROVISION_CHECK_FAIL;c=candidate();rejected(&c);assert(probes==1&&sntps==1&&before("candidate","sntp")&&before("sntp","probe"));
    /* Queue boundary injects a real portal submit; actual owner dispatch consumes
     * it once, then fake empty receive exits the otherwise infinite RTOS loop. */
    reset();snapshot.wifi_state=CONFIG_WIFI_ABSENT;probe_result.auth=PROVISION_CHECK_FAIL;inject_action=1;owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;assert(probes==1&&!commits&&held&&paused&&!setup.commands->full);
    /* Actual owner loop discards queued candidate if deadline has elapsed. */
    reset();snapshot.wifi_state=CONFIG_WIFI_ABSENT;inject_action=2;owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;assert(!held&&!paused&&!commits&&!probes&&!setup.commands->full&&!setup.active);
}
static void test_lease_security(void) {
    /* Consumers retain A/rev7, but authenticated console has already persisted
     * target B/rev8 with an old-target pending receipt. Never rebase on B. */
    reset();pending=true;assert(external_patch()==ESP_OK&&revision==8);assert(window_enter()==ESP_ERR_INVALID_STATE);assert(setup.frozen&&held&&paused&&!lease&&!setup.lease_held);assert(begins==1&&snapshots==0&&!portal_starts&&!commits&&!probes&&!restores&&!ends);assert(!strstr(trace,"ap_start")&&!strstr(trace,"prepare"));
    /* The initial owner snapshot must also reject startup/consumer revision
     * mismatch, even when that newer snapshot claims WiFi is absent. */
    reset();pending=true;assert(external_patch()==ESP_OK);snapshot.wifi_state=CONFIG_WIFI_ABSENT;owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;assert(setup.startup_error==ESP_ERR_INVALID_STATE&&!setup.active&&!begins&&!portal_starts&&!commits);wifi_provisioning_activate();assert(!button_calls&&!setup.activated);
    reset();begin_error=ESP_FAIL;assert(window_enter()==ESP_FAIL);assert(setup.frozen&&held&&paused&&!lease&&!snapshots&&!commits&&!portal_starts&&!ends);
    /* Failure after acquiring the lease is closed until reset, not an end(). */
    reset();snapshot_error=ESP_FAIL;assert(window_enter()==ESP_ERR_INVALID_STATE);assert(setup.frozen&&held&&paused&&lease&&setup.lease_held&&!ends&&!portal_starts);assert(external_patch()==ESP_ERR_INVALID_STATE&&!patch_writes);
    /* First auto works without a button/health activation, but ordinary patch
     * remains excluded across the entire active window. */
    reset();snapshot.wifi_state=CONFIG_WIFI_ABSENT;owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;assert(setup.active&&lease&&setup.lease_held&&!ends&&!button_calls);assert(external_patch()==ESP_ERR_INVALID_STATE&&!patch_writes);
    /* Inject console CAS after leave's revision sample, between simulated
     * restore getters, at worker unpause and inside local HTTP resume. */
    reset();enter();wifi_provisioning_activate();private_lab=attack_restore=attack_revision_check=true;trace[0]=0;window_leave();assert(!lease&&!setup.lease_held&&ends==1&&!held&&!paused&&!setup.active&&revision==7&&!patch_writes);assert(patch_attempts==5);assert(before("patch_rejected","restore")&&before("restore_coherent","release")&&before("release","unpause")&&before("unpause","http_start")&&before("publish","lease_end"));assert(external_patch()==ESP_OK&&patch_writes==1&&revision==8);assert(before("lease_end","patch_written"));
    /* Durable/uncertain paths do not surrender the lease before reset. The
     * successful reboot case is additionally checked by esp_restart fake. */
    reset();enter();commit_error=ESP_FAIL;revision=0;config_setup_candidate_t c=candidate();candidate_verify(&c);window_leave();assert(lease&&setup.lease_held&&!ends&&held&&paused);assert(external_patch()==ESP_ERR_INVALID_STATE&&!patch_writes);
    /* A rescan may complete after the fixed window. Real owner must stop and
     * restore without exposing another AP, password or extended window. */
    reset();snapshot.wifi_state=CONFIG_WIFI_ABSENT;inject_action=3;owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;assert(portal_starts==1&&restores==1&&!restored_credentials&&!setup.active&&!lease&&ends==1&&!commits&&!probes&&!held&&!paused);
    reset();clean();assert(wifi_provisioning_start(true,0)==ESP_ERR_INVALID_STATE);assert(!allocations&&!setup.commands);
}
static void test_fixed_ap_key_windows(void) {
    reset();enter();char password[PROVISION_AP_KEY_PASSWORD_CAPACITY],csrf[65];
    strcpy(password,setup.password);strcpy(csrf,setup.csrf);
    assert(key_calls==1&&random_calls==1&&before("random","ap_key")&&before("ap_key","prepare"));
    window_leave();zeroed(setup.password,sizeof setup.password);zeroed(setup.csrf,sizeof setup.csrf);
    portal_starts=0;begins=ends=0;trace[0]=0;enter();
    assert(!strcmp(password,setup.password)&&strcmp(csrf,setup.csrf));
    assert(key_calls==2&&random_calls==2);window_leave();
    reset();key_error=ESP_FAIL;assert(window_enter()==ESP_FAIL);
    assert(key_calls==1&&!portal_starts&&!setup.active&&!strstr(trace,"prepare")&&!held&&!paused);
    zeroed(setup.password,sizeof setup.password);zeroed(setup.csrf,sizeof setup.csrf);
    reset();random_error=ESP_FAIL;assert(window_enter()==ESP_FAIL&&key_calls==0&&!portal_starts);
    reset();mac_error=ESP_FAIL;assert(window_enter()==ESP_FAIL&&key_calls==0&&!portal_starts);
    reset();key_size=63;enter();assert(strlen(setup.password)==63&&strlen(first_password)==63);
    window_leave();zeroed(setup.password,sizeof setup.password);
}
static void test_preverify(void) {
    reset();enter();wifi_provisioning_activate();
    config_setup_candidate_t c=candidate();
    assert(preverify(NULL,&c)==ESP_OK);
    command_t q={0};assert(xQueueReceive(setup.commands,&q,0)&&q.action==PREVERIFY);
    candidate_run(&q.candidate,false);zeroed(&q.candidate,sizeof q.candidate);
    assert(!commits&&probes==1&&portal_starts==2&&held&&paused);
    assert(!strcmp(setup.state,"verified")&&setup.operation==1);
    char json[4096];assert(status_json(NULL,json,sizeof json)==ESP_OK);
    assert(strstr(json,"\"csq\":14")&&strstr(json,"\"fw_version\":927")&&strstr(json,"10.64.12.8"));
    assert(!strstr(json,"NEW_WIFI_SECRET")&&!strstr(json,"NEW_ACCESS_SECRET"));
    assert(submit(NULL,&c)==ESP_OK);
    assert(xQueueReceive(setup.commands,&q,0)&&q.action==VERIFY);
    static config_setup_candidate_t final;
    final=q.candidate;wipe(&q,sizeof q);
    if(!setjmp(escape))candidate_verify(&final);
    assert(commits==1&&probes==2&&setup.committed_revision==8);
    assert(!strcmp(setup.state,"saved_rebooting")&&held&&paused&&lease);
    assert(!accepting());zeroed(&final,sizeof final);
    reset();enter();probe_result.auth=PROVISION_CHECK_FAIL;c=candidate();
    candidate_run(&c,false);assert(!commits&&!strcmp(setup.state,"failed"));
}
int main(void) {
#if CONFIG_CAB_ETHERNET_CELLULAR_ONLY || CONFIG_CAB_ETHERNET_ONLY
    reset();snapshot.wifi_state=CONFIG_WIFI_ABSENT;
    owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;
    assert(!setup.active&&!paused&&!held&&!portal_starts);
    wifi_provisioning_activate();physical_press(NULL);assert(setup.commands->full);
    owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;
    assert(setup.active&&paused&&held&&portal_starts==1);
    reset();snapshot.wifi_state=CONFIG_WIFI_ABSENT;snapshot.values.access_key[0]=0;
    owner_running=true;if(!setjmp(escape))owner(NULL);owner_running=false;
    assert(setup.active&&portal_starts==1);
    clean();puts("PASS field offline boot, missing enrollment and manual maintenance");
    return 0;
#endif
    test_preverify();test_fixed_ap_key_windows();test_firstauto();test_callback();test_validation();test_receipt_and_commit();test_leave_and_failures();test_additional_boundaries();test_lease_security();clean();puts("PASS real provisioning controller: auto/callback/secrets/quiesce/6-layer/epoch/deadline/receipt/CAS/reboot/cleanup");puts("PASS startup revision binding + lease held through restore/getter-CAS attacks/HTTP resume; success+uncertain retain lease; rescan deadline never reopens AP");return 0; }
