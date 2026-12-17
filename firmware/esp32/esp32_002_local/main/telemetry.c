#include "telemetry.h"
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "event_journal.h"
#include "network_manager.h"
#include "server_session.h"
#include "wifi_link.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "ml307_at.h"
#include "adh_local.h"
#include "ota_service.h"
esp_err_t telemetry_snapshot(char *json, size_t capacity, network_transport_t link)
{
    if (!json || !capacity) return ESP_ERR_INVALID_ARG;
    const char *transport;
    switch (link) {
    case NETWORK_NONE: transport = "none"; break;
    case NETWORK_WIFI: transport = "wifi"; break;
    case NETWORK_CELLULAR: transport = "cellular"; break;
    case NETWORK_ETHERNET: transport = "ethernet"; break;
    default: return ESP_ERR_INVALID_ARG;
    }
    char rssi[16] = "null"; int signal;
    if (link == NETWORK_WIFI && wifi_link_rssi(&signal)) snprintf(rssi, sizeof rssi, "%d", signal);
    event_journal_stats_t stats;
    esp_err_t e = event_journal_get_stats(&stats);
    char events[128] = "null";
    if (e == ESP_OK) snprintf(events, sizeof events, "{\"durable\":%u,\"staged\":%u,\"storageError\":%d,\"stagingDropsBoot\":%u}", (unsigned)stats.durable_count, (unsigned)stats.staged_count, stats.storage_error, (unsigned)stats.staged_drops);
    adh_local_status_t adh; adh_local_status(&adh);
    ml307_status_t cell; ml307_at_status(&cell);
    char cell_dbm[16] = "null", cell_raw[16] = "null";
    if (cell.rssi <= 31 && cell.state != ML307_DISABLED) {
        snprintf(cell_dbm, sizeof cell_dbm, "%d", -113 + 2*(int)cell.rssi);
        snprintf(cell_raw, sizeof cell_raw, "%u", cell.rssi);
    }
    if (link == NETWORK_CELLULAR) memcpy(rssi, cell_dbm, sizeof rssi);
    static const char *const pdp_states[] = {"unknown", "inactive", "active_without_address", "ready"};
    const char *pdp_state = (unsigned)cell.pdp_state < sizeof pdp_states/sizeof pdp_states[0] ? pdp_states[cell.pdp_state] : "unknown";
    char active_cid[16] = "null", ipv4[sizeof cell.ipv4 + 2] = "null", ipv6[sizeof cell.ipv6 + 2] = "null";
    /* The modem parser owns address validation. Only the actually selected,
     * active, addressed PDP is exposed; CID 0 is valid and is not a sentinel. */
    if (cell.pdp_state == ML307_PDP_READY) {
        snprintf(active_cid, sizeof active_cid, "%u", cell.active_cid);
        if (cell.ipv4[0]) snprintf(ipv4, sizeof ipv4, "\"%s\"", cell.ipv4);
        if (cell.ipv6[0]) snprintf(ipv6, sizeof ipv6, "\"%s\"", cell.ipv6);
    }
    adh_local_operation_status_t operation; adh_local_operation_status(&operation);
    char last[192] = "null", refusal[160] = "null";
    if (operation.refusal_reason)
        snprintf(refusal, sizeof refusal, "{\"commandId\":\"%.36s\",\"reason\":\"%s\",\"uptimeMs\":\"%llu\"}",
                 operation.refusal_id, operation.refusal_reason, (unsigned long long)operation.refusal_ms);
    static const char *const outcomes[] = {"accepted", "not_sent", "unknown", "busy", "rejected"};
    if (operation.available && (unsigned)operation.result < sizeof outcomes/sizeof outcomes[0])
        snprintf(last, sizeof last, "{\"row\":%u,\"column\":%u,\"result\":\"%s\",\"uptimeMs\":\"%llu\"}", operation.row, operation.column, outcomes[operation.result], (unsigned long long)operation.uptime_ms);
    ota_service_status_t ota; ota_service_status(&ota);
    char ota_json[256], release[24] = "null";
    if (ota.enabled) snprintf(release, sizeof release, "%lu", (unsigned long)ota.running_release);
    snprintf(ota_json, sizeof ota_json, "{\"enabled\":%s,\"phase\":\"%s\",\"lastResult\":%d,\"lastCheckMs\":\"%llu\",\"runningRelease\":%s}",
        ota.enabled?"true":"false", ota.phase?ota.phase:"unknown", ota.last_result, (unsigned long long)ota.last_check_ms, release);
    int n = snprintf(json, capacity, "{\"transport\":\"%s\",\"rssiDbm\":%s,\"uptimeMs\":\"%llu\",\"resetReason\":%u,\"freeHeapBytes\":%u,\"events\":%s,\"adh\":{\"online\":%s,\"qualified\":%s,\"busy\":%s,\"firmwareVersion\":%u,\"modelCode\":%u,\"capability\":%u},\"cellular\":{\"state\":%u,\"simReady\":%s,\"registered\":%s,\"attached\":%s,\"pdpState\":\"%s\",\"pdpContextCount\":%u,\"activeCid\":%s,\"ipv4\":%s,\"ipv6\":%s,\"rssiRaw\":%s,\"rssiDbm\":%s,\"rssiCached\":true},\"operation\":{\"last\":%s,\"unknownCountBoot\":%lu,\"fc10AckCountBoot\":%lu,\"lastRefusal\":%s},\"ota\":%s,\"diagnostics\":{\"networkState\":%u,\"cellularTlsCapable\":%s}}",
        transport, rssi, (unsigned long long)(esp_timer_get_time()/1000), (unsigned)esp_reset_reason(), (unsigned)esp_get_free_heap_size(), events,
        adh.online?"true":"false", adh.qualified?"true":"false", adh.busy?"true":"false", adh.fw_version, adh.model_code, adh.capability,
        cell.state, cell.sim_ready?"true":"false", cell.registered?"true":"false", cell.attached?"true":"false", pdp_state, cell.pdp_context_count, active_cid, ipv4, ipv6, cell_raw, cell_dbm,
        last, (unsigned long)operation.unknown_count, (unsigned long)operation.fc10_ack_count, refusal, ota_json, network_manager_state(), ml307_at_https_available()?"true":"false");
#if CONFIG_CAB_ETHERNET_ONLY
    if (n > 1 && (size_t)n < capacity) {
        network_lease_retry_stats_t retries = network_manager_lease_retry_stats();
        char counts[160];
        int size = snprintf(counts, sizeof counts,
            ",\"leaseRetry\":{\"used\":%lu,\"recovered\":%lu,\"escalated\":%lu},\"edgeReply\":{\"poll\":%lu,\"result\":%lu}",
            (unsigned long)retries.used, (unsigned long)retries.recovered, (unsigned long)retries.escalated,
            (unsigned long)retries.edge_poll, (unsigned long)retries.edge_result);
        if (size > 0 && (size_t)size < sizeof counts && (size_t)n + size < capacity) {
            memcpy(json + n - 2, counts, size);
            n += size;
            memcpy(json + n - 2, "}}", 3);
        }
        network_wired_failure_t f = network_manager_last_wired_failure();
        if (f.request) {
            char detail[192];
            int len = snprintf(detail, sizeof detail,
                ",\"lastWireFailure\":{\"request\":\"%s\",\"stage\":\"%s\",\"uptimeMs\":\"%llu\",\"durationMs\":%u,\"reused\":%s,\"retries\":%u}",
                f.request, f.stage, (unsigned long long)f.uptime_ms, (unsigned)f.duration_ms,
                f.reused ? "true" : "false", f.retries);
            /* The optional detail may never crowd out a valid READY. */
            if (len > 0 && (size_t)len < sizeof detail && (size_t)n + len < capacity) {
                memcpy(json + n - 2, detail, len);
                n += len;
                memcpy(json + n - 2, "}}", 3);
            }
        }
        const network_cold_retry_stats_t *c = &retries.cold;
        if (c->attempt) {
            /* n = validated recoveries [poll,result] this boot; last =
             * [operation,attempt,mainDNS,backupDNS,TCP+TLS,first,valid,total]. */
            char detail[128];
            int len = snprintf(detail, sizeof detail,
                ",\"coldRetry\":{\"n\":[%lu,%lu],\"last\":[\"%s\",%u,%d,%d,%d,%d,%d,%d]}",
                (unsigned long)c->poll, (unsigned long)c->result, c->last_result ? "result" : "poll",
                c->attempt, c->main_dns_ms, c->backup_dns_ms, c->tcp_tls_ms,
                c->first_ms, c->valid_ms, c->total_ms);
            if (len > 0 && (size_t)len < sizeof detail && (size_t)n + len < capacity) {
                memcpy(json + n - 2, detail, len);
                n += len;
                memcpy(json + n - 2, "}}", 3);
            }
        }
    }
#endif
    return n < 0 || (size_t)n >= capacity ? ESP_ERR_INVALID_SIZE : ESP_OK;
}
static const cJSON *unique(const cJSON *o, const char *name)
{
    const cJSON *found = NULL, *p;
    if (!cJSON_IsObject(o)) return NULL;
    cJSON_ArrayForEach(p, o) if (p->string && !strcmp(p->string, name)) { if (found) return NULL; found = p; }
    return found;
}
static bool equal(const cJSON *o, const char *key, const char *expected)
{
    const char *value = cJSON_GetStringValue(unique(o, key)); return value && !strcmp(value, expected);
}
esp_err_t telemetry_upload_one(void)
{
    if (!server_session_ready() || server_session_legacy_mode()) return ESP_ERR_INVALID_STATE;
    event_journal_record_t event;
    esp_err_t e = event_journal_peek(&event);
    if (e != ESP_OK) return e;
    uint32_t generation = server_session_generation();
    char hex[EVENT_JOURNAL_PAYLOAD_MAX * 2 + 1];
    if (event.payload_len > EVENT_JOURNAL_PAYLOAD_MAX) return ESP_ERR_INVALID_SIZE;
    for (unsigned i = 0; i < event.payload_len; ++i) snprintf(hex + i*2, 3, "%02x", event.payload[i]);
    hex[event.payload_len*2] = 0;
    char body[1024], response[512];
    int n = snprintf(body, sizeof body, "{\"version\":1,\"type\":\"DEVICE_EVENT\",\"sessionId\":\"%s\",\"generation\":%lu,\"id\":\"%s\",\"sequence\":\"%llu\",\"uptimeMs\":\"%llu\",\"eventType\":%u,\"encoding\":\"hex\",\"payload\":\"%s\"}",
        server_session_id(), (unsigned long)generation, event.id, (unsigned long long)event.sequence, (unsigned long long)event.uptime_ms, event.type, hex);
    if (n < 0 || n >= (int)sizeof body) return ESP_ERR_INVALID_SIZE;
    e = server_session_post("events", body, response, sizeof response);
    if (e != ESP_OK) return e;
    /* Flat acknowledgement only: reject escapes (including decoded NUL), nested
     * objects and arrays before invoking the general JSON parser. */
    for (const char *p = response + (*response ? 1 : 0); *p; ++p)
        if (*p == '\\' || *p == '{' || *p == '[') return ESP_ERR_INVALID_RESPONSE;
    cJSON *ack = cJSON_ParseWithOpts(response, NULL, true);
    const cJSON *v = unique(ack, "version"), *g = unique(ack, "generation");
    bool accepted = cJSON_IsNumber(v) && v->valuedouble == 1 && cJSON_IsNumber(g) && g->valuedouble == generation &&
        equal(ack, "type", "EVENT_ACK") && equal(ack, "id", event.id) && equal(ack, "sessionId", server_session_id()) &&
        server_session_command_allowed(generation);
    cJSON_Delete(ack);
    return accepted ? event_journal_ack(event.id) : ESP_ERR_INVALID_RESPONSE;
}
