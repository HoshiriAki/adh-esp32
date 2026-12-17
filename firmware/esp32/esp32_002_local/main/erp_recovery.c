#include "sdkconfig.h"
#include "erp_recovery.h"
#include "ethernet_observation.h"
#include "adh_local.h"
#include "ml307_at.h"
#include "event_journal.h"
#include "network_manager.h"
#include "runtime_events.h"
#include "wifi_provisioning.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

#define STORAGE_RESTART_SEC (15u * 60u)
#if CONFIG_CAB_ETHERNET_ONLY
#define CHECK_SEC 1u
#define FIRST_RESTART_SEC 45u
#define HEALTHY_PERIOD_SEC 60u
#define ACK_GAP_SEC 10u
#define OUTAGE_SAMPLE_SEC 30u
#else
#define CHECK_SEC 15u
#define FIRST_RESTART_SEC STORAGE_RESTART_SEC
#define MODEM_RECOVERY_SEC (4u * 60u)
#define HEALTHY_PERIOD_SEC (10u * 60u)
#define ACK_GAP_SEC 120u
#define OUTAGE_SAMPLE_SEC 90u
#endif
#define OUTAGE_SAMPLE_INTERVAL_SEC (10u * 60u)
#define MAX_BACKOFF_SHIFT 4u

static atomic_uint worker_sec, fault_sec;
static atomic_flag claim_guard = ATOMIC_FLAG_INIT;
static const char *const tag = "erp_recovery";

typedef struct {
    uint32_t count, streak;
    uint32_t offline_sec, worker_age_sec, uptime_sec, route;
    uint32_t reason, pending_event, forced;
    uint8_t last_ack_route, cell_cached, cell_state, sim, reg, attached, pdp, csq;
} recovery_record_t;

static unsigned now_sec(void)
{
    return (unsigned)(esp_timer_get_time() / 1000000);
}

void erp_recovery_note_storage_fault(void)
{
    unsigned expected = 0, now = now_sec();
    atomic_compare_exchange_strong(&fault_sec, &expected, now ? now : 1);
}
bool erp_recovery_storage_fault(void) { return atomic_load(&fault_sec) != 0; }
void erp_recovery_worker_progress(void) { atomic_store(&worker_sec, now_sec()); }
bool erp_recovery_claim_begin(void) { return !atomic_flag_test_and_set(&claim_guard); }
void erp_recovery_claim_end(void) { atomic_flag_clear(&claim_guard); }

static unsigned restart_after(unsigned streak)
{
#if CONFIG_CAB_ETHERNET_ONLY
    if (!streak) return FIRST_RESTART_SEC;
    return streak == 1 ? 60u : 90u;
#else
    return FIRST_RESTART_SEC << (streak > MAX_BACKOFF_SHIFT ? MAX_BACKOFF_SHIFT : streak);
#endif
}

/* A single small NVS record changes only on restart, delivery of its diagnostic
 * or sustained recovery. It survives a full event queue and a power cycle. */
static esp_err_t blob_io(const char *key, void *record, size_t bytes, bool write)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open("erp_recovery", write ? NVS_READWRITE : NVS_READONLY, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND && !write) return ESP_OK;
    if (e != ESP_OK) return e;
    if (write) {
        e = nvs_set_blob(h, key, record, bytes);
        if (e == ESP_OK) e = nvs_commit(h);
    } else {
        size_t size = bytes;
        e = nvs_get_blob(h, key, record, &size);
        if (e == ESP_OK && size != bytes) e = ESP_ERR_INVALID_SIZE;
        if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;
    }
    nvs_close(h);
    return e;
}

static esp_err_t record_io(recovery_record_t *record, bool write)
{
    return blob_io("state_v2", record, sizeof *record, write);
}

typedef struct {
    uint32_t uptime, last_ack, worker, route, ack_route, unix_sec;
    ethernet_observation_t eth;
} outage_sample_t;

typedef struct {
    outage_sample_t pending;
    uint32_t previous_ack, last_capture, last_attempt;
    bool loaded, saved, appended;
} outage_diag_t;

/* Supervisor only. One persisted sample retained across reset, including a
 * full event queue. Append uses the existing durable event ID/ACK path. A
 * reset after append and before clearing the slot can repeat this diagnostic.
 * The boot-relative capture and ACK times in its payload stay unchanged. */
static void capture_outage(outage_diag_t *diag, unsigned now, unsigned ack, unsigned worker)
{
    if (diag->last_attempt && now - diag->last_attempt < 60u) return;
    outage_sample_t *p = &diag->pending;
    if (!diag->loaded) {
        *p = (outage_sample_t){0};
        if (blob_io("outage_v1", p, sizeof *p, false) != ESP_OK) {
            diag->last_attempt = now;
            return; /* never overwrite a record that could not be read */
        }
        diag->loaded = true;
        diag->saved = p->uptime != 0;
    }
    if (!p->uptime) {
        if (!ack || now < ack || now - ack < OUTAGE_SAMPLE_SEC || ack == diag->previous_ack ||
            (diag->last_capture && now - diag->last_capture < OUTAGE_SAMPLE_INTERVAL_SEC)) return;
        ethernet_observation_t eth = ethernet_link_observation();
        unsigned route = network_manager_transport(), ack_route = network_manager_last_ack_route();
        if (network_manager_last_ack_sec() != ack) return;
        time_t wall = time(NULL);
        *p = (outage_sample_t){ .uptime = now, .last_ack = ack, .worker = worker,
            .unix_sec = wall >= 1735689600 && (uint64_t)wall <= UINT32_MAX ? (uint32_t)wall : 0,
            .route = route, .ack_route = ack_route, .eth = eth };
        diag->previous_ack = ack;
        diag->last_capture = now;
    }
    diag->last_attempt = now;
    if (!diag->saved && !diag->appended && blob_io("outage_v1", p, sizeof *p, true) == ESP_OK) diag->saved = true;
    if (!diag->appended) {
        char message[EVENT_JOURNAL_PAYLOAD_MAX + 1];
        int n = snprintf(message, sizeof message,
            "{\"phase\":\"offline_snapshot\",\"uptimeSec\":%u,\"lastAckSec\":%u,\"workerSec\":%u,"
            "\"unixSec\":%u,\"route\":%u,\"ackRoute\":%u,\"ethInit\":%u,\"linkUp\":%u,\"dhcpBound\":%u,\"ipReady\":%u}",
            (unsigned)p->uptime, (unsigned)p->last_ack, (unsigned)p->worker,
            (unsigned)p->unix_sec, (unsigned)p->route, (unsigned)p->ack_route, p->eth.initialized, p->eth.link_up,
            p->eth.dhcp_bound, p->eth.address_ready);
        if (n <= 0 || (size_t)n >= sizeof message || event_journal_append(RUNTIME_EVENT_NETWORK,
            message, (size_t)n, (uint64_t)p->uptime * 1000, NULL) != ESP_OK) return;
        diag->appended = true;
    }
    outage_sample_t cleared = {0};
    /* Even a failed commit may actually have landed. Always clear the fallback
     * slot after a successful journal append; retry only this marker. */
    if (blob_io("outage_v1", &cleared, sizeof cleared, true) != ESP_OK) return;
    diag->pending = cleared;
    diag->saved = diag->appended = false;
}

static esp_err_t publish_record(const recovery_record_t *record)
{
    char cell[80] = "null";
    if (record->cell_cached)
        snprintf(cell, sizeof cell, "{\"state\":%u,\"sim\":%u,\"reg\":%u,\"att\":%u,\"pdp\":%u,\"csq\":%u}",
                 record->cell_state, record->sim, record->reg, record->attached, record->pdp, record->csq);
    char payload[EVENT_JOURNAL_PAYLOAD_MAX + 1];
    int n = snprintf(payload, sizeof payload,
        "{\"phase\":\"auto_restart\",\"reason\":\"%s\",\"count\":%lu,\"streak\":%lu,"
        "\"offlineSec\":%lu,\"workerIdleSec\":%lu,\"route\":%lu,\"lastAckRoute\":%u,\"forced\":%s,\"cell\":%s}",
        record->reason == 5 ? "poll_stalled" : record->reason == 4 ? "wired_request_failed" : record->reason == 3 ? "provisioning_stalled" : record->reason == 2 ? "claim_storage_fault" : record->reason == 1 ? "erp_worker_stalled" : "no_authenticated_ack",
        (unsigned long)record->count, (unsigned long)record->streak,
        (unsigned long)record->offline_sec, (unsigned long)record->worker_age_sec,
        (unsigned long)record->route, record->last_ack_route, record->forced ? "true" : "false", cell);
    if (n < 0 || (size_t)n >= sizeof payload) return ESP_ERR_INVALID_SIZE;
    return event_journal_append(RUNTIME_EVENT_ERROR, payload, (size_t)n,
                                (uint64_t)record->uptime_sec * 1000, NULL);
}

static void monitor(void *unused)
{
    (void)unused;
    outage_diag_t outage = {0};
    recovery_record_t record = {0};
    if (record_io(&record, false) != ESP_OK) {
        ESP_LOGE(tag, "Recovery history unavailable");
        record = (recovery_record_t){.streak = MAX_BACKOFF_SHIFT};
    }
    unsigned started = now_sec(), healthy_since = 0, portal_since = 0;
    bool storage_reported = false;
#if CONFIG_CAB_ETHERNET_ONLY
    unsigned previous_ack = 0;
#else
    bool modem_requested = false;
#endif
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(CHECK_SEC * 1000));
        unsigned ack = network_manager_last_ack_sec(), fault = atomic_load(&fault_sec);
        unsigned progress = atomic_load(&worker_sec), now = now_sec();
        capture_outage(&outage, now, ack, progress);
        bool portal = wifi_provisioning_active();
        if (!portal) portal_since = 0;
        else if (!portal_since) portal_since = now;
        /* Physical setup windows normally close in ten minutes. A dead setup
         * owner must not permanently freeze a provisioned field cabinet. */
        bool portal_stalled = portal_since && now - portal_since >= 3600;
        if (fault && !storage_reported) {
            const char message[] = "{\"phase\":\"claims_suspended\",\"reason\":\"claim_storage_fault\"}";
            storage_reported = event_journal_submit(RUNTIME_EVENT_ERROR, message, sizeof message - 1, (uint64_t)now * 1000) == ESP_OK;
        }
        if (record.pending_event && publish_record(&record) == ESP_OK) {
            record.pending_event = 0;
            if (record_io(&record, true) != ESP_OK) ESP_LOGE(tag, "Recovery delivery marker unavailable");
        }
#if !CONFIG_CAB_ETHERNET_ONLY
        if (ack && now - ack <= ACK_GAP_SEC) modem_requested = false;
#endif
        bool healthy = !fault && ack && now - ack <= ACK_GAP_SEC;
#if CONFIG_CAB_ETHERNET_ONLY
        if (network_manager_poll_stalled(now, 0)) healthy = false;
#endif
        if (healthy) {
#if CONFIG_CAB_ETHERNET_ONLY
            /* Only verified replies span a healthy period. An isolated old
             * reply or a supervisory scheduling gap must not rearm fast resets. */
            if (!healthy_since || !previous_ack || ack - previous_ack > ACK_GAP_SEC) healthy_since = ack;
            previous_ack = ack;
            unsigned healthy_until = ack;
#else
            if (!healthy_since) healthy_since = now;
            unsigned healthy_until = now;
#endif
            if (record.streak && healthy_until >= healthy_since && healthy_until - healthy_since >= HEALTHY_PERIOD_SEC) {
                record.streak = 0;
                if (record_io(&record, true) != ESP_OK) ESP_LOGE(tag, "Backoff reset unavailable");
            }
        } else healthy_since = 0;
        unsigned offline = now - (ack ? ack : started);
        unsigned worker_age = now - (progress ? progress : started);
        unsigned limit = restart_after(record.streak);

#if !CONFIG_CAB_ETHERNET_ONLY
        /* Before restarting the ESP, give the modem one radio re-registration
         * per outage. The modem worker owns UART and checks freshness again. */
        if (!modem_requested && !fault && offline >= MODEM_RECOVERY_SEC && offline < limit &&
            !wifi_provisioning_active() && erp_recovery_claim_begin()) {
            if (adh_local_maintenance_acquire() == ESP_OK) {
                if (network_manager_last_ack_sec() == ack && !wifi_provisioning_active())
                    modem_requested = ml307_at_request_reregistration() == ESP_OK;
                adh_local_maintenance_release();
            }
            erp_recovery_claim_end();
        }
#endif
        /* A local storage fault with a healthy ERP connection keeps its own
         * recovery schedule, independent of the fast network timeout. */
        unsigned storage_limit = STORAGE_RESTART_SEC << (record.streak > MAX_BACKOFF_SHIFT ? MAX_BACKOFF_SHIFT : record.streak);
        bool fault_due = fault && now - fault >= storage_limit;
        bool poll_stalled = false;
#if CONFIG_CAB_ETHERNET_ONLY
        poll_stalled = network_manager_poll_stalled(now, limit);
#endif
        if ((!fault_due && !poll_stalled && offline < limit) || (portal && !portal_stalled)) continue;
        bool claim = erp_recovery_claim_begin();
        bool bus = claim && adh_local_maintenance_acquire() == ESP_OK;
        /* In normal operation wait for the actual claim and maintenance locks.
         * A dead owner cannot release a lock. The emergency path requires both
         * no progress AND no verified ACK well beyond the 15-minute OTA cap.
         * Pending claims were precommitted UNKNOWN; downloads use the inactive slot. */
        bool forced = !bus && offline >= limit && offline >= 3600 && (worker_age >= 3600 || portal_stalled || wifi_provisioning_reboot_required());
#if CONFIG_CAB_ETHERNET_ONLY
        if (poll_stalled && !network_manager_poll_stalled(now_sec(), limit)) {
            if (bus) adh_local_maintenance_release();
            if (claim) erp_recovery_claim_end();
            continue;
        }
#endif
        if ((!bus && !forced) || (!fault_due && network_manager_last_ack_sec() != ack) ||
            (forced && !portal_stalled && !wifi_provisioning_reboot_required() && atomic_load(&worker_sec) != progress) ||
            (wifi_provisioning_active() && !portal_stalled)) {
            if (bus) adh_local_maintenance_release();
            if (claim) erp_recovery_claim_end();
            continue;
        }
        if (record.count < UINT32_MAX) ++record.count;
        if (record.streak < UINT32_MAX) ++record.streak;
        record.offline_sec = offline;
        record.worker_age_sec = worker_age;
        record.uptime_sec = now;
        record.route = network_manager_transport();
        if (ack) record.last_ack_route = network_manager_last_ack_route();
#if CONFIG_CAB_ETHERNET_ONLY
        record.cell_cached = 0;
#else
        /* Static storage avoids spending the supervisor stack on the full PDP
         * cache. Never wait on the potentially failed modem or its status lock. */
        static ml307_status_t cell;
        record.cell_cached = ml307_at_try_status(&cell);
        if (record.cell_cached) {
            record.cell_state = cell.state;
            record.sim = cell.sim_ready;
            record.reg = cell.registered;
            record.attached = cell.attached;
            record.pdp = cell.pdp_state;
            record.csq = cell.rssi <= 31 ? cell.rssi : 99;
        }
#endif
        record.reason = portal_stalled || wifi_provisioning_reboot_required() ? 3 : fault_due ? 2 : poll_stalled ? 5 : worker_age >= FIRST_RESTART_SEC ? 1 : 0;
        record.forced = forced;
        record.pending_event = 1;
        /* Save first so a full/busy event journal cannot eat the reason. On
         * a storage fault still try the independent event partition. */
        if (record_io(&record, true) != ESP_OK) {
            ESP_LOGE(tag, "Recovery history write failed");
            (void)publish_record(&record);
        }
        ESP_LOGW(tag, "Restart after %u seconds without ERP ACK; worker idle %u seconds", offline, worker_age);
        esp_restart();
    }
}

esp_err_t erp_recovery_start(void)
{
    return xTaskCreate(monitor, "erp_recovery", 4096, NULL, 3, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
