#include <assert.h>
#include <setjmp.h>
#include <string.h>
#include "../main/erp_recovery.c"

static jmp_buf done;
static unsigned clock_sec, ack, stop_at, writes, events;
static bool portal, bus_busy, worker_live, server_live, storage_fault, queue_full;
static recovery_record_t disk;
static outage_sample_t outage_disk;
static unsigned outage_writes, outage_events;
static char last_outage[EVENT_JOURNAL_PAYLOAD_MAX + 1];
ethernet_observation_t ethernet_link_observation(void)
{
    return (ethernet_observation_t){.initialized = 1, .link_up = 1};
}
static unsigned requests, until;
static unsigned ack_at, lock_claim_at;
static bool ack_during_lock;

esp_err_t ml307_at_request_reregistration(void) {++requests;return ESP_OK;}
bool ml307_at_try_status(ml307_status_t *s)
{ *s=(ml307_status_t){.state=ML307_REGISTERED, .registered=true, .pdp_state=ML307_PDP_READY, .rssi=12};return true; }
network_transport_t network_manager_last_ack_route(void) {return NETWORK_CELLULAR;}
bool wifi_provisioning_reboot_required(void) {return false;}
#if CONFIG_CAB_ETHERNET_ONLY
static unsigned fail_at;
bool network_manager_poll_stalled(unsigned now, unsigned limit) { return fail_at && now >= fail_at && now - fail_at >= limit; }
#endif

int64_t esp_timer_get_time(void) { return (int64_t)clock_sec * 1000000; }
int xTaskCreate(void (*task)(void*), const char *name, int stack, void *p, int priority, void *handle)
{ (void)name; (void)p; (void)handle; assert(task==monitor && priority>0 && stack>=4096); return pdPASS; }
void vTaskDelay(unsigned ms)
{
    clock_sec += ms/1000;
    if (clock_sec > stop_at) longjmp(done, 1);
    if (worker_live) erp_recovery_worker_progress();
    if (server_live || clock_sec<=until || clock_sec == ack_at) ack=clock_sec;
    if (clock_sec == lock_claim_at) assert(erp_recovery_claim_begin());
    if (storage_fault) erp_recovery_note_storage_fault();
}
void esp_restart(void) { longjmp(done, 2); }
uint32_t network_manager_last_ack_sec(void) { return ack; }
network_transport_t network_manager_transport(void) { return NETWORK_ETHERNET; }
bool wifi_provisioning_active(void) { return portal; }
esp_err_t adh_local_maintenance_acquire(void)
{
    if (ack_during_lock) ack = clock_sec;
    return bus_busy ? ESP_ERR_NO_MEM : ESP_OK;
}
void adh_local_maintenance_release(void) {}
esp_err_t event_journal_append(uint16_t type,const void *p,size_t n,uint64_t time,event_journal_record_t *out)
{
    (void)out;
    if (type == RUNTIME_EVENT_NETWORK) {
        assert(n <= EVENT_JOURNAL_PAYLOAD_MAX && time > 0 && strstr(p, "offline_snapshot"));
        if (queue_full) return ESP_ERR_NO_MEM;
        ++outage_events;
        memcpy(last_outage, p, n); last_outage[n] = 0;
        return ESP_OK;
    }
    assert(type==RUNTIME_EVENT_ERROR && n<=256 && time>0 && strstr(p,"auto_restart")); if(queue_full)return ESP_ERR_NO_MEM; ++events; return ESP_OK; }
esp_err_t event_journal_submit(uint16_t type,const void *p,size_t n,uint64_t time)
{ assert(type==RUNTIME_EVENT_ERROR && n && time>0 && strstr(p,"claims_suspended")); return ESP_OK; }
int nvs_open(const char *ns,int mode,nvs_handle_t *h)
{ assert(!strcmp(ns,"erp_recovery"));*h=mode;return ESP_OK; }
void nvs_close(nvs_handle_t h) {(void)h;}
int nvs_get_blob(nvs_handle_t h,const char *k,void *p,size_t *n)
{
    if (!strcmp(k, "outage_v1")) {
        assert(h == NVS_READONLY && *n == sizeof outage_disk);
        memcpy(p, &outage_disk, *n); return ESP_OK;
    }
    assert(h==NVS_READONLY && !strcmp(k,"state_v2") && *n==sizeof disk);memcpy(p,&disk,*n);return ESP_OK; }
int nvs_set_blob(nvs_handle_t h,const char *k,const void *p,size_t n)
{
    if (!strcmp(k, "outage_v1")) {
        assert(h == NVS_READWRITE && n == sizeof outage_disk);
        memcpy(&outage_disk, p, n); ++outage_writes; return ESP_OK;
    }
    assert(h==NVS_READWRITE && !strcmp(k,"state_v2") && n==sizeof disk);memcpy(&disk,p,n);++writes;return ESP_OK; }
int nvs_commit(nvs_handle_t h) {(void)h;return ESP_OK;}
static int run(unsigned duration)
{
    clock_sec=ack=0;stop_at=duration;atomic_store(&worker_sec,0);atomic_store(&fault_sec,0);
    atomic_flag_clear(&claim_guard);
    int r=setjmp(done);if(!r) monitor(NULL);return r;
}
int main(void)
{
    assert(erp_recovery_start()==ESP_OK);
    /* No successful connection yet: omit cold-start outages. A short hiccup
     * also stays silent. Queue-full keeps the first actual sample across boots. */
    outage_diag_t diag = {0};
    capture_outage(&diag, 120, 0, 100);
    ack = 90;
    capture_outage(&diag, ack + OUTAGE_SAMPLE_SEC - 1, ack, 100);
    assert(!outage_writes && !outage_events);
    queue_full = true;
    capture_outage(&diag, 180, ack, 150);
    capture_outage(&diag, 240, ack, 238);
    assert(outage_disk.uptime == 180 && outage_disk.worker == 150 && outage_writes == 1);
    diag = (outage_diag_t){0}; queue_full = false; ack = 0;
    capture_outage(&diag, 15, ack, 14);
    assert(!outage_disk.uptime && outage_events == 1 && strstr(last_outage, "\"lastAckSec\":90") &&
           strstr(last_outage, "\"linkUp\":1") && strstr(last_outage, "\"dhcpBound\":0"));
    ack = 100; capture_outage(&diag, 200, ack, 195);
    capture_outage(&diag, 1200, ack, 1150);
    assert(outage_events == 2); /* Same outage is never periodically recreated. */
    ack = 1210; capture_outage(&diag, 1300, ack, 1290);
    assert(outage_events == 3);
    worker_live=true;server_live=true;assert(run(24*3600)==1 && !writes);
#if CONFIG_CAB_ETHERNET_ONLY
    /* A lone eight-second poll timeout with a recovered authenticated session
     * must not reboot the board. Failed polls spanning the threshold must,
     * even if session heartbeats keep the lower-level connection online. */
    server_live = true; fail_at = 24;
    assert(run(68) == 1 && disk.count == 0);
    assert(run(70) == 2 && clock_sec == 69 && disk.reason == 5 && disk.count == 1);
    server_live = false; until = 17;
    assert(run(76) == 1 && disk.count == 1);
    disk = (recovery_record_t){0}; bus_busy = true;
    assert(run(65) == 1 && !disk.count);
    bus_busy = false; lock_claim_at = 7;
    assert(run(65) == 1 && !disk.count);
    lock_claim_at = 0; fail_at = 0; until = 0;
    /* First cold boot with no prior verified connection. */
    server_live = false;
    assert(run(50) == 2 && clock_sec == 45 && disk.count == 1 && !disk.cell_cached);
    const unsigned retry_seconds[] = {60, 90, 90, 90, 90};
    for (size_t i = 0; i < sizeof retry_seconds / sizeof retry_seconds[0]; ++i) {
        assert(run(950) == 2 && clock_sec == retry_seconds[i]);
    }
    assert(!requests);
    disk.streak = 1;
    until = 30; ack_at = 65; /* 35 s gap; two partial periods cannot rearm. */
    assert(run(75) == 1 && disk.streak == 1);
    until = 59; ack_at = 0;
    assert(run(65) == 1 && disk.streak == 1); /* No credit while silent. */
    until = 61; fail_at = 66;
    assert(run(105) == 1 && disk.streak == 0);
    until = fail_at = 0;
    server_live = true;
    assert(run(61) == 1 && !disk.streak);
    server_live = false;
    until = 30;
    unsigned previous_outages = outage_events;
    assert(run(80) == 2 && clock_sec == 75 && disk.offline_sec == 45);
    assert(outage_events == previous_outages + 1 && !disk.cell_cached && !requests);

    disk = (recovery_record_t){0};
    ack_at = 74;  /* Connectivity returns 44 s from the preceding ACK. */
    assert(run(118) == 1 && disk.count == 0);
    ack_at = 0;
    ack_during_lock = true; /* New ACK arrives after expiry, before commit. */
    assert(run(250) == 1 && disk.count == 0);
    ack_during_lock = false;

    bus_busy = true; /* Active operation holds the maintenance lock. */
    assert(run(250) == 1 && !disk.count);
    bus_busy = false; lock_claim_at = 10;
    assert(run(250) == 1 && !disk.count);
    lock_claim_at = 0;

    portal = true; until = 0;
    assert(run(1000) == 1 && !disk.count);
    portal = false;
    storage_fault = server_live = true;
    assert(run(1000) == 2 && clock_sec == 901 && disk.reason == 2 && !requests);
    puts("Wired-only supervisor PASS: soft recovery first; 45/60/90 s persistent failed polls or silent outage, verified 60 s rearm, no modem requests, network return, claim/maintenance locks, storage and provisioning.");
#else
    server_live=false;assert(run(1800)==2 && clock_sec==900 && disk.count==1 && !disk.reason && requests==1 && disk.csq==12 && disk.reg);
    queue_full=true;assert(run(3600)==2 && clock_sec==1800 && disk.count==2 && !events);
    queue_full=false;worker_live=false;assert(run(4000)==2 && clock_sec==3600 && disk.reason==1);
    server_live=worker_live=true;assert(run(7200)==1 && !disk.streak && events==2);
    unsigned prior=writes;assert(run(7200)==1 && writes==prior);
    storage_fault=true;assert(run(1000)==2 && disk.reason==2 && clock_sec==915);
    storage_fault=server_live=worker_live=false;bus_busy=true;disk=(recovery_record_t){0};
    assert(run(3700)==2 && clock_sec==3600 && disk.forced);
    disk=(recovery_record_t){0};portal=true;assert(run(1800)==1 && !disk.count);
    assert(run(7200)==2 && disk.forced && disk.reason==3 && clock_sec>=3600);
    disk=(recovery_record_t){0};portal=false;bus_busy=false;worker_live=true;
    until=600;requests=0;assert(run(2000)==2 && clock_sec==1500 && requests==1);
    assert(disk.last_ack_route==NETWORK_CELLULAR && disk.route==NETWORK_ETHERNET && disk.cell_cached && disk.csq==12);
    puts("Dual-transport supervisor PASS: 15/30/60 min outage, modem retry, stalled worker, storage, OTA/door lock and portal.");
#endif
    disk.count=UINT32_MAX;disk.streak=UINT32_MAX;disk.offline_sec=UINT32_MAX;
    disk.worker_age_sec=UINT32_MAX;disk.reason=0;assert(publish_record(&disk)==ESP_OK);
}
