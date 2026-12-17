/* No hardware: actual journal C and verbatim worker persist/execute. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include <time.h>
#include "../main/erp_journal.c"

static unsigned char disk[sizeof(journal_store_t)], staged[sizeof(journal_store_t)];
static size_t disk_size, staged_size;
static int fault, sends, reports, adh_calls;
static bool lose_receipt_response;
static int64_t esp_timer_get_time(void) { return 0; }
static bool session_allowed, utc_current, expire_session_at_final_guard;
static atomic_bool quiesce_requested;
static unsigned storage_faults;
void erp_recovery_note_storage_fault(void) { ++storage_faults; }
static uint32_t network_generation, session_generation;
static erp_gateway_outcome_t reported_outcome;
static erp_journal_t journal;
static const char *TAG = "test";
#define ESP_LOGE(tag_, ...) do { (void)(tag_); if (0) printf(__VA_ARGS__); } while (0)
#define ESP_LOGW(tag_, ...) ESP_LOGE(tag_, __VA_ARGS__)
#define ESP_LOGI(tag_, ...) ESP_LOGE(tag_, __VA_ARGS__)
static const char *esp_err_to_name(esp_err_t e) { (void)e; return "mock"; }

typedef enum { ADH_OPEN_ACCEPTED, ADH_OPEN_NOT_SENT, ADH_OPEN_UNKNOWN,
    ADH_OPEN_BUSY, ADH_OPEN_REJECTED } adh_open_result_t;
static adh_open_result_t physical_result = ADH_OPEN_UNKNOWN;
bool network_manager_is_current(uint32_t g) { return g != 0 && g == network_generation; }
bool server_session_command_allowed(uint32_t g) { return session_allowed && g == session_generation; }
/* Gateway is only the UTC expiry predicate now; it does NOT authorize session
 * or generation. The real worker must compose those independent guards. */
bool erp_gateway_command_is_current(const erp_gateway_command_t *c) { return c && utc_current; }
bool erp_gateway_valid_id(const char *id)
{
    if (!id || strlen(id) != 36) return false;
    for (unsigned i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (id[i] != '-') return false; }
        else if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return false;
    }
    return true;
}
esp_err_t erp_gateway_report(const char *id, erp_gateway_outcome_t outcome)
{ assert(erp_gateway_valid_id(id)); ++reports; reported_outcome = outcome; return lose_receipt_response ? ESP_FAIL : ESP_OK; }
static adh_open_result_t adh_open_e100_command(uint8_t row, uint8_t column, const char *id,
    bool (*guard)(const void *), const void *ctx)
{
    assert(row && column && erp_gateway_valid_id(id)); ++adh_calls;
    if (expire_session_at_final_guard) session_allowed = false;
    if (!guard(ctx)) return ADH_OPEN_NOT_SENT;
    ++sends; return physical_result;
}
static void adh_local_note_refusal(const char *id,const char *reason){assert(id && reason);}
#include "worker_execute.h"

esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *h)
{ assert(!strcmp(ns, "erp_ops")); if (!disk_size && mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND; *h = 1; return ESP_OK; }
void nvs_close(nvs_handle_t h) { assert(h == 1); }
esp_err_t nvs_get_blob(nvs_handle_t h, const char *k, void *out, size_t *n)
{
    assert(h == 1 && !strcmp(k, "last_claim"));
    if (!disk_size) return ESP_ERR_NVS_NOT_FOUND;
    if (out) { assert(*n >= disk_size); memcpy(out, disk, disk_size); }
    *n = disk_size; return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *k, const void *in, size_t n)
{
    assert(h == 1 && !strcmp(k, "last_claim") && n <= sizeof staged);
    if (fault == 1) return ESP_FAIL;
    memcpy(staged, in, n); staged_size = n; return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h)
{
    assert(h == 1); if (fault == 2) return ESP_FAIL;
    memcpy(disk, staged, staged_size); disk_size = staged_size;
    return fault == 3 ? ESP_FAIL : ESP_OK;
}
static void reboot(void)
{ memset(&store, 0, sizeof store); loaded = false; fault = 0; assert(erp_journal_load(&journal) == ESP_OK); }
static void fresh(void)
{
    lose_receipt_response=false; storage_faults=0;
    disk_size = staged_size = 0; sends = reports = adh_calls = 0;
    session_allowed = utc_current = true; expire_session_at_final_guard = false;
    network_generation = session_generation = 1;
    physical_result = ADH_OPEN_UNKNOWN; reboot();
}
static erp_gateway_command_t command(unsigned id, int64_t expiry)
{
    erp_gateway_command_t c = {.row = 1, .column = 1, .expires_at_ms = expiry, .generation = 1};
    snprintf(c.id, sizeof c.id, "%08x-0000-0000-0000-000000000000", id); return c;
}
static void settle(void) { erp_journal_t r = journal; r.pending = false; assert(persist(&r) == ESP_OK); }

int main(void)
{
    fresh();
    erp_gateway_command_t reoffer=command(42,5000);
    physical_result=ADH_OPEN_ACCEPTED;
    assert(execute(&reoffer,1)==ESP_OK && sends==1 && journal.pending);
    for(unsigned i=0;i<12;i++) {
        if(i==3 || i==8) reboot();
        assert(execute(&reoffer,1)==ESP_OK && sends==1);
        assert(reported_outcome==ERP_GATEWAY_ACCEPTED);
        if(i==4) settle();
    }
    puts("PASS R15 reoffer: original claim plus twelve duplicate deliveries and two resets produce just one physical call");
    fresh(); erp_gateway_command_t a = command(1, 1000), b = command(2, 2000);
    assert(execute(&a, 1) == ESP_OK); settle();
    physical_result = ADH_OPEN_ACCEPTED;
    assert(execute(&b, 1) == ESP_OK); settle(); reboot();
    a.expires_at_ms = 3000; assert(execute(&a, 1) == ESP_OK);
    assert(sends == 2 && reports == 1 && reported_outcome == ERP_GATEWAY_UNKNOWN);
    b.expires_at_ms = 4000; assert(execute(&b, 1) == ESP_OK);
    assert(sends == 2 && reported_outcome == ERP_GATEWAY_ACCEPTED);
    puts("PASS actual worker A(unknown)->B(accepted)->reboot->A/B changed-expiry: no repeat FC10");

    /* More than 64 claims remain operational; unchanged expiry is caught by watermark. */
    for (unsigned i = 3; i <= 130; ++i) {
        erp_gateway_command_t c = command(i, (int64_t)i * 1000);
        assert(execute(&c, 1) == ESP_OK); settle();
    }
    assert(store.count == 64 && sends == 130); reboot();
    erp_journal_t found;
    assert(!erp_journal_find(a.id, &found));
    a.expires_at_ms = 1000; assert(execute(&a, 1) == ESP_OK); assert(sends == 130);
    erp_gateway_command_t retained = command(100, 999999);
    assert(execute(&retained, 1) == ESP_OK && sends == 130);
    puts("PASS bounded 64-UUID ring wraps without business lockout; old expiry watermark survives reboot");

    /* Legacy last_claim migrates only when a new complete blob commits. */
    fresh(); journal_record_t old = {.expires_at_ms = 42, .version = 1, .pending = 1,
        .outcome = ERP_GATEWAY_UNKNOWN}; memcpy(old.id, a.id, sizeof old.id);
    memcpy(disk, &old, sizeof old); disk_size = sizeof old; reboot();
    assert(journal.pending && erp_journal_find(a.id, &found));
    assert(disk_size == sizeof old); settle(); assert(disk_size == sizeof store);
    reboot(); assert(!journal.pending && erp_journal_find(a.id, &found));
    puts("PASS legacy v1 retained and atomically migrated without erase");

    for (int f = 1; f <= 3; ++f) {
        fresh(); a = command(1, 1000); b = command(2, 2000);
        assert(execute(&a, 1) == ESP_OK); settle(); fault = f;
        assert(execute(&b, 1) != ESP_OK && sends == 1); /* claim commit ambiguity: NO FC10 */
        reboot(); assert(erp_journal_find(a.id, &found));
        assert(erp_journal_find(b.id, &found) == (f == 3));
        assert(journal.expires_at_ms == (f == 3 ? 2000 : 1000));
        if (f == 3) { assert(journal.pending && journal.outcome == ERP_GATEWAY_UNKNOWN);
            assert(execute(&b, 1) == ESP_OK && sends == 1); }
    }
    puts("PASS set/commit/lost-commit-ACK faults: atomic history+claim+watermark; no actuation on uncertain claim");

    fresh(); a = command(1, 1000); assert(execute(&a, 1) == ESP_OK);
    erp_journal_t result = journal; result.outcome = ERP_GATEWAY_ACCEPTED;
    fault = 2; assert(persist(&result) != ESP_OK); reboot();
    assert(journal.pending && journal.outcome == ERP_GATEWAY_UNKNOWN);
    assert(execute(&a, 1) == ESP_OK && sends == 1);
    result = journal; result.expires_at_ms++; assert(erp_journal_save(&result) != ESP_OK);
    disk[0] ^= 1; assert(erp_journal_load(&result) != ESP_OK);
    puts("PASS uncertain outcome remains spent unknown; expiry mutation/corrupt schema fail closed");

    for (int reason = 0; reason < 5; ++reason) {
        fresh(); a=command(1,1000);
        if(reason==0) session_allowed=false;
        if(reason==1) utc_current=false;
        if(reason==2) network_generation=2;
        if(reason==3) a.generation=2;
        if(reason==4) session_generation=2;
        assert(execute(&a,1)==ESP_OK && !sends && !adh_calls && !reports);
        assert(journal.pending && journal.outcome==ERP_GATEWAY_NOT_SENT && disk_size);
        lose_receipt_response=true;
        report_pending();
        assert(reports==1 && reported_outcome==ERP_GATEWAY_NOT_SENT && journal.pending);
        reboot();
        lose_receipt_response=false; session_allowed=utc_current=true;
        a.generation=network_generation=session_generation=1;
        assert(execute(&a,1)==ESP_OK && !sends && !adh_calls);
        assert(reports==2 && reported_outcome==ERP_GATEWAY_NOT_SENT);
        report_pending(); assert(!journal.pending);
        reboot(); assert(execute(&a,1)==ESP_OK && !sends && !adh_calls &&
                         reported_outcome==ERP_GATEWAY_NOT_SENT);
    }
    puts("PASS all five pre-actuation refusals persist original not_sent before any HTTP; dropped reply, repeated ticket and two reboots never change the outcome or send FC10");
    for(int blocked=0;blocked<=1;++blocked) for(int nvs_fault=1;nvs_fault<=3;++nvs_fault) {
        fresh(); a=command(42,6000);
        session_allowed=!blocked;fault=nvs_fault;
        assert(execute(&a,1)!=ESP_OK && storage_faults==1 && !reports && !sends && !adh_calls);
        reboot();session_allowed=true;physical_result=ADH_OPEN_ACCEPTED;
        if(nvs_fault==3) {
            assert(journal.pending && journal.outcome==(blocked ? ERP_GATEWAY_NOT_SENT : ERP_GATEWAY_UNKNOWN));
            assert(execute(&a,1)==ESP_OK && !sends && !adh_calls && reported_outcome==journal.outcome);
        } else {
            assert(!journal.pending && !disk_size);
            assert(execute(&a,1)==ESP_OK && sends==1 && journal.pending && journal.outcome==ERP_GATEWAY_ACCEPTED);
            assert(execute(&a,1)==ESP_OK && sends==1 && reported_outcome==ERP_GATEWAY_ACCEPTED);
        }
    }
    puts("PASS six storage fault outcomes: zero terminal report on unconfirmed commit; reload committed tombstone/unknown or execute an unreported and never-sent valid claim once");
    fresh(); a = command(1, 1000); expire_session_at_final_guard = true;
    assert(execute(&a, 1) == ESP_OK && sends == 0 && adh_calls == 1);
    assert(journal.pending && journal.outcome == ERP_GATEWAY_NOT_SENT);
    assert(erp_journal_find(a.id, &found) && found.outcome == ERP_GATEWAY_NOT_SENT);
    reboot(); session_allowed = true; expire_session_at_final_guard = false;
    assert(execute(&a, 1) == ESP_OK && sends == 0 && adh_calls == 1);
    puts("PASS session expires at final ADH guard: zero FC10, spent claim survives reboot, no retry");
    return 0;
}
