#include "ota_service.h"
#include "erp_https.h"
#include "event_journal.h"
#include "runtime_events.h"
#include "esp_ota_ops.h"
#include "nvs.h"
#include "r1_ota_fixture.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The new image is another compilation of the actual service with release 2. */
esp_err_t next_report_boot(void);
esp_err_t next_confirm_boot_health(bool healthy);
static const char origin[] = "https://updates.example";
static const char auth[] = "Bearer local-host-fixture";
static const uint32_t grant = 17;
static uint32_t generation = 17;
static int lease, acquisitions, releases, opens, closes, begins, writes, aborts, commits;
static int safety_calls, unsafe_at, drop_generation, damage, truncate_image, fail_native_commit;
static int confirmations, rollbacks, selected, active;
static bool fail_committed_event, wrong_native_version, wrong_native_project, no_native_description;
static esp_partition_t factory = {0x10000, 0x100000, ESP_PARTITION_SUBTYPE_APP_FACTORY};
static esp_partition_t slots[] = {{0x120000, 0x200000, 16}, {0x320000, 0x200000, 17}};
static esp_ota_img_states_t slot_state[] = {ESP_OTA_IMG_VALID, ESP_OTA_IMG_VALID};
static const esp_app_desc_t old_app = {.project_name="gateway", .version="1.0", .app_elf_sha256={1}};
static const esp_app_desc_t new_app = {.project_name="gateway", .version="2.0", .app_elf_sha256={2}};
static unsigned char status_blob[128], staged_blob[128];
static size_t status_len, staged_len, position;
static const char *phases[] = {"announced", "downloaded", "integrity_checked", "boot_committed",
                              "pending_verify", "healthy", "rolled_back", "deferred", "failed"};
enum {ANNOUNCED, DOWNLOADED, INTEGRITY_CHECKED, COMMITTED, PENDING, HEALTHY, ROLLED_BACK, DEFERRED, FAILED};
static int phase_count[sizeof phases / sizeof *phases];
static size_t pretend_journal_count;

esp_err_t event_journal_get_stats(event_journal_stats_t *out)
{ *out = (event_journal_stats_t){.durable_count=pretend_journal_count}; return ESP_OK; }
esp_err_t event_journal_append(uint16_t type, const void *data, size_t len, uint64_t time,
                              event_journal_record_t *record)
{
    (void)time; (void)record;
    char payload[192];
    assert(type==RUNTIME_EVENT_OTA && len < sizeof payload);
    memcpy(payload,data,len); payload[len]=0;
    assert(!strstr(payload,"updates.example") && !strstr(payload,auth));
    for (size_t i=0; i<sizeof phases/sizeof *phases; ++i) {
        char needle[64];
        snprintf(needle,sizeof needle,"\"phase\":\"%s\"",phases[i]);
        if (!strstr(payload,needle)) continue;
        assert(strstr(payload,i==HEALTHY ? "\"boot_health_confirmed\":true" :
                                         "\"boot_health_confirmed\":false"));
        assert(i!=HEALTHY || (confirmations==1 && active==1 && slot_state[1]==ESP_OTA_IMG_VALID));
        assert(i!=ROLLED_BACK || (active==0 && slot_state[1]==ESP_OTA_IMG_INVALID));
        if (i==COMMITTED && fail_committed_event) return ESP_ERR_NO_MEM;
        ++phase_count[i];
        return ESP_OK;
    }
    assert(!"unknown OTA phase"); return ESP_FAIL;
}
esp_err_t event_journal_submit(uint16_t type, const void *p, size_t n, uint64_t t)
{ (void)type; (void)p; (void)n; (void)t; assert(!"R1 OTA must use durable journal records"); return ESP_FAIL; }
int64_t esp_timer_get_time(void) { return 1000000; }

esp_err_t nvs_open_from_partition(const char *part, const char *space, nvs_open_mode_t mode, nvs_handle_t *h)
{
    assert(!strcmp(part,"event_log") && !strcmp(space,"ota_status"));
    if (mode==NVS_READONLY && !status_len) return ESP_ERR_NVS_NOT_FOUND;
    *h=mode; return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h,const char *key,void *data,size_t *n)
{ assert(h==NVS_READONLY && !strcmp(key,"attempt_v1") && *n>=status_len); memcpy(data,status_blob,status_len); *n=status_len; return ESP_OK; }
esp_err_t nvs_set_blob(nvs_handle_t h,const char *key,const void *data,size_t n)
{ assert(h==NVS_READWRITE && !strcmp(key,"attempt_v1") && n<=sizeof staged_blob); memcpy(staged_blob,data,n); staged_len=n; return ESP_OK; }
esp_err_t nvs_erase_key(nvs_handle_t h,const char *key)
{ assert(h==NVS_READWRITE && !strcmp(key,"attempt_v1")); staged_len=0; return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t h)
{ assert(h==NVS_READWRITE); memcpy(status_blob,staged_blob,staged_len); status_len=staged_len; return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; }

esp_err_t adh_local_maintenance_acquire(void)
{ assert(!lease); lease=1; ++acquisitions; return ESP_OK; }
void adh_local_maintenance_release(void) { assert(lease); lease=0; ++releases; }
static bool safe(void *ctx) { assert(lease && ctx==&safety_calls); return ++safety_calls!=unsafe_at; }
bool network_manager_is_current(uint32_t n) { return n && generation==n; }
static esp_err_t stream_open(void *ctx,const char *url,void **out)
{
    const https_ota_binding_t *b=ctx;
    assert(lease && b->generation==grant && network_manager_is_current(b->generation));
    assert(!strcmp(b->origin,origin) && !strcmp(b->authorization,auth));
    assert(!strcmp(url,"https://updates.example/image.bin"));
    ++opens; position=0; *out=&position; return ESP_OK;
}
static int stream_read(void *stream,void *buf,size_t n)
{
    assert(lease && stream==&position && n>=32);
    if (drop_generation) { ++generation; drop_generation=0; }
    size_t total=sizeof test_image - (size_t)truncate_image;
    if (position>=total) return 0;
    if (n>total-position) n=total-position;
    if (n>32) n=32;
    memcpy(buf,test_image+position,n); position+=n;
    if (damage) ((unsigned char *)buf)[0]^=1;
    return (int)n;
}
static bool stream_valid(void *s) { assert(s==&position); return network_manager_is_current(grant); }
static void stream_close(void *s) { assert(s==&position && lease); ++closes; }
ota_transport_t https_ota_transport_announced(const https_ota_binding_t *binding)
{ return (ota_transport_t){.ctx=(void *)binding,.open=stream_open,.read=stream_read,.valid=stream_valid,.close=stream_close}; }

const esp_partition_t *esp_ota_get_running_partition(void) { return &slots[active]; }
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *p) { assert(!p); return &slots[1-active]; }
const esp_partition_t *esp_partition_find_first(int type,int subtype,const char *label)
{ assert(type==ESP_PARTITION_TYPE_APP && !label); return subtype==16 ? &slots[0] : subtype==17 ? &slots[1] : subtype==0 ? &factory : NULL; }
esp_err_t esp_flash_get_size(void *p,uint32_t *size) { assert(!p); *size=8u*1024*1024; return ESP_OK; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p,esp_ota_img_states_t *out)
{ assert(p==&slots[0] || p==&slots[1]); *out=slot_state[p==&slots[1]]; return ESP_OK; }
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{ assert(active==1 && slot_state[1]==ESP_OTA_IMG_PENDING_VERIFY); slot_state[1]=ESP_OTA_IMG_VALID; ++confirmations; return ESP_OK; }
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void)
{ assert(active==1 && slot_state[1]==ESP_OTA_IMG_PENDING_VERIFY); slot_state[1]=ESP_OTA_IMG_INVALID; active=selected=0; ++rollbacks; return ESP_OK; }
esp_err_t esp_ota_begin(const esp_partition_t *p,size_t size,esp_ota_handle_t *h)
{ assert(lease && p==&slots[1] && !active && size==sizeof test_image); ++begins; *h=3; return ESP_OK; }
esp_err_t esp_ota_write(esp_ota_handle_t h,const void *p,size_t n)
{ assert(lease && h==3 && p && n); ++writes; return ESP_OK; }
esp_err_t esp_ota_end(esp_ota_handle_t h) { assert(lease && h==3); return ESP_OK; }
esp_err_t esp_ota_abort(esp_ota_handle_t h) { assert(lease && h==3); ++aborts; return ESP_OK; }
esp_err_t esp_ota_get_partition_description(const esp_partition_t *p,esp_app_desc_t *out)
{
    assert(p==&slots[0] || p==&slots[1]); *out=p==&slots[1]?new_app:old_app;
    if (wrong_native_version) strcpy(out->version,"unexpected-native-version");
    if (wrong_native_project) strcpy(out->project_name,"unexpected-native-project");
    return ESP_OK;
}
const esp_app_desc_t *esp_app_get_description(void) { return no_native_description ? NULL : active ? &new_app : &old_app; }
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{
    assert(lease && !active && p==&slots[1] && status_len>0);
    if (fail_native_commit) return ESP_FAIL;
    selected=1; ++commits; return ESP_OK;
}

static esp_err_t install(const char *json,const char *where,uint32_t gen)
{
    safety_calls=0;
    return ota_service_install_announced(json,strlen(json),where,auth,gen,safe,&safety_calls);
}
static void state(const char *phase,uint32_t counter)
{
    ota_service_status_t status;
    ota_service_status(&status);
    assert(status.enabled && status.running_release==1);
    assert(!strcmp(status.phase,phase) && status.counter==counter);
    if (counter==2) assert(!strcmp(status.version,"2.0"));
}
int main(int argc, char **argv)
{
    assert(argc==2);
    assert(https_ota_origin_matches(origin,"https://updates.example/firmware.bin?q=x"));
    assert(!https_ota_origin_matches(origin,"https://updates.example.evil/image.bin"));
    assert(!https_ota_origin_matches(origin,"https://updates.example@evil/image.bin"));
    assert(!https_ota_origin_matches(origin,"https://updates.example:444/image.bin"));
    assert(!https_ota_origin_matches(origin,"https://updates.example//evil/image.bin"));
    assert(!https_ota_origin_matches(origin,"https://updates.example/image.bin#x"));
    assert(!https_ota_origin_matches(origin,"https://updates.example"));
    assert(!https_ota_origin_matches("https://127.0.0.1","https://127.0.0.1/artifact"));
    assert(!https_ota_origin_matches("https://host%2f.evil","https://host%2f.evil/artifact"));
    assert(ota_service_report_boot()==ESP_OK);
    assert(ota_service_persist_boot_commit()==ESP_ERR_INVALID_STATE);
    assert(install("{\"schema\":1,\"available\":false}",origin,grant)==ESP_ERR_INVALID_ARG);
    assert(install(announcement,"https://wrong.example",grant)==ESP_ERR_INVALID_ARG);
    assert(install(announcement,origin,grant+1)==ESP_ERR_INVALID_STATE);
    for (size_t i = 0; i < sizeof malformed / sizeof *malformed; ++i)
        assert(install(malformed[i],origin,grant)==ESP_ERR_INVALID_ARG);
    assert(install(oversized,origin,grant)==ESP_ERR_INVALID_SIZE);
    assert(install(wrong_origin_path,origin,grant)==ESP_ERR_INVALID_ARG);
    assert(install(wrong_target,origin,grant)==ESP_ERR_INVALID_VERSION);
    assert(install(wrong_model,origin,grant)==ESP_ERR_INVALID_VERSION);
    assert(install(same_version,origin,grant)==ESP_ERR_INVALID_VERSION);
    no_native_description=true;
    assert(install(announcement,origin,grant)==ESP_ERR_NOT_SUPPORTED);
    no_native_description=false;
    assert(install(old_release,origin,grant)==ESP_ERR_INVALID_VERSION);
    assert(!acquisitions && !opens && !begins && !commits);
    pretend_journal_count=EVENT_JOURNAL_CAPACITY-3;
    assert(install(announcement,origin,grant)==ESP_ERR_NO_MEM);
    state("deferred",2); assert(!acquisitions && !opens);
    pretend_journal_count=0;
    unsafe_at=1;
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_STATE);
    state("deferred",2); assert(acquisitions==releases && !opens && !begins);
    unsafe_at=0; drop_generation=1;
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_STATE);
    assert(opens==closes && acquisitions==releases && aborts==1 && !commits);
    generation=grant; truncate_image=1;
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_SIZE); truncate_image=0;
    damage=1;
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_CRC); damage=0;
    assert(phase_count[DOWNLOADED]==1 && !phase_count[INTEGRITY_CHECKED]);
    slots[1].address+=0x1000;
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_SIZE);
    slots[1].address-=0x1000;
    int before_layout_opens=opens;
    factory.size+=0x1000;
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_SIZE);
    factory.size-=0x1000;
    slots[1].subtype=ESP_PARTITION_SUBTYPE_APP_FACTORY;
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_SIZE);
    slots[1].subtype=ESP_PARTITION_SUBTYPE_APP_OTA_1;
    assert(opens==before_layout_opens && !commits);
    wrong_native_version=true;
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_VERSION); wrong_native_version=false;
    wrong_native_project=true;
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_VERSION); wrong_native_project=false;
    assert(!phase_count[INTEGRITY_CHECKED] && !status_len && !commits);
    fail_native_commit=1;
    assert(install(announcement,origin,grant)==ESP_FAIL && status_len && !commits);
    assert(ota_service_report_boot()==ESP_OK && !status_len && !phase_count[ROLLED_BACK]);
    fail_native_commit=0; fail_committed_event=true;
    assert(install(announcement,origin,grant)==ESP_OK && commits==1 && selected==1 && !active);
    assert(!confirmations && !rollbacks && !phase_count[COMMITTED]);
    state("boot_committed",2);
    assert(ota_service_persist_boot_commit()==ESP_ERR_NO_MEM && status_len);
    assert(install(announcement,origin,grant)==ESP_ERR_INVALID_STATE && commits==1);
    fail_committed_event=false;
    assert(ota_service_persist_boot_commit()==ESP_OK);
    assert(ota_service_persist_boot_commit()==ESP_OK && phase_count[COMMITTED]==1);
    assert(phase_count[INTEGRITY_CHECKED]==2 && phase_count[DOWNLOADED]==5);
    assert(!phase_count[HEALTHY] && !lease && opens==closes && acquisitions==releases && writes);
    active=selected; slot_state[1]=ESP_OTA_IMG_PENDING_VERIFY;
    assert(next_report_boot()==ESP_OK && phase_count[PENDING]==1 && !phase_count[HEALTHY]);
    if (!strcmp(argv[1],"healthy")) {
        assert(next_confirm_boot_health(true)==ESP_OK);
        assert(confirmations==1 && !rollbacks && phase_count[HEALTHY]==1 && !status_len);
    } else if (!strcmp(argv[1],"rollback")) {
        assert(next_confirm_boot_health(false)!=ESP_OK);
        assert(!confirmations && rollbacks==1 && !phase_count[HEALTHY]);
        assert(next_report_boot()==ESP_OK && phase_count[ROLLED_BACK]==1 && !status_len);
    } else {
        assert(!strcmp(argv[1],"counter"));
        /* Wrong compiled release counter despite the observed native image. */
        assert(ota_service_confirm_boot_health(true)==ESP_ERR_INVALID_VERSION);
        assert(!confirmations && rollbacks==1 && !phase_count[HEALTHY]);
        assert(next_report_boot()==ESP_OK && phase_count[ROLLED_BACK]==1 && !status_len);
    }
    printf("PASS WSS OTA unsigned policy/SHA/lease/generation/durability and native %s\n",argv[1]);
    return 0;
}
