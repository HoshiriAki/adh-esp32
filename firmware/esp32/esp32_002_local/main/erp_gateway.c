#include "erp_gateway.h"
#include "network_manager.h"
#include "cJSON.h"
#include "config_store.h"
#if CONFIG_CAB_ETHERNET_ONLY
#include "runtime_random.h"
#include "esp_timer.h"
#endif

#include <stdio.h>
#include <string.h>
#include <sys/time.h>

enum {
    RESPONSE_CAPACITY = 640,
    MAX_COMMAND_TTL_MS = 17000,
};
static const int64_t earliest_epoch_seconds = 1735689600; // 2025-01-01T00:00:00Z
static char base_url[128];
static char site_id[33];
static char authorization[7 + 192 + 1];
static bool configured;

static bool ascii_alphanumeric(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

esp_err_t erp_gateway_init(void)
{
    configured = false;
    memset(authorization, 0, sizeof authorization);
    size_t size = sizeof base_url;
    esp_err_t error = config_store_get_str("erp_cfg", "base_url", base_url, &size);
    if (error == ESP_OK) {
        size = sizeof site_id;
        error = config_store_get_str("erp_cfg", "site_id", site_id, &size);
    }
    if (error == ESP_OK) {
        size = sizeof authorization - 7;
        error = config_store_get_str("erp_cfg", "token", authorization + 7, &size);
    }
    if (error != ESP_OK) return error;

    /* Config Store validates persisted origin/site/token on load and commit. */
    memcpy(authorization, "Bearer ", 7);
    configured = true;
    return ESP_OK;
}

bool erp_gateway_valid_id(const char *id)
{
    if (!id || strlen(id) != 36) return false;
    for (size_t i = 0; i < 36; i++) {
        const char c = id[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

static int digits(const char *s, unsigned count)
{
    int number = 0;
    for (unsigned i = 0; i < count; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        number = number * 10 + (s[i] - '0');
    }
    return number;
}

static bool leap_year(int year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static bool parse_utc_ms(const char *s, int64_t *milliseconds)
{
    if (!s || strlen(s) != 24 || s[4] != '-' || s[7] != '-' || s[10] != 'T' ||
        s[13] != ':' || s[16] != ':' || s[19] != '.' || s[23] != 'Z') {
        return false;
    }
    int year = digits(s, 4), month = digits(s + 5, 2), day = digits(s + 8, 2);
    int hour = digits(s + 11, 2), minute = digits(s + 14, 2), second = digits(s + 17, 2);
    int fraction = digits(s + 20, 3);
    static const unsigned days_in_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (year < 2025 || month < 1 || month > 12 || day < 1 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59 || second < 0 || second > 59 || fraction < 0) {
        return false;
    }
    if ((unsigned)day > days_in_month[month - 1] + (month == 2 && leap_year(year))) return false;
    int64_t days = 0;
    for (int y = 1970; y < year; y++) days += leap_year(y) ? 366 : 365;
    for (int m = 1; m < month; m++) days += days_in_month[m - 1] + (m == 2 && leap_year(year));
    days += day - 1;
    *milliseconds = (((days * 24 + hour) * 60 + minute) * 60 + second) * 1000 + fraction;
    return true;
}

bool erp_gateway_command_is_current(const erp_gateway_command_t *command)
{
    struct timeval now;
    if (!command || gettimeofday(&now, NULL) != 0 || now.tv_sec < earliest_epoch_seconds) return false;
    int64_t now_ms = (int64_t)now.tv_sec * 1000 + now.tv_usec / 1000;
    return now_ms < command->expires_at_ms && command->expires_at_ms - now_ms <= MAX_COMMAND_TTL_MS;
}

static const cJSON *unique_member(const cJSON *object, const char *name)
{
    if (!cJSON_IsObject(object)) return NULL;
    const cJSON *found = NULL;
    const cJSON *member;
    cJSON_ArrayForEach(member, object) {
        if (strcmp(member->string, name) == 0) {
            if (found) return NULL;
            found = member;
        }
    }
    return found;
}

static bool member_equals(const cJSON *object, const char *key, const char *value)
{
    const char *member = cJSON_GetStringValue(unique_member(object, key));
    return member && strcmp(member, value) == 0;
}

static bool read_coordinate(const cJSON *object, const char *key, unsigned max, unsigned *number)
{
    const cJSON *member = unique_member(object, key);
    if (!cJSON_IsNumber(member) || !(member->valuedouble >= 1 && member->valuedouble <= max)) return false;
    unsigned value = (unsigned)member->valuedouble;
    if (value != member->valuedouble) return false;
    *number = value;
    return true;
}

static cJSON *parse_response(const char *body)
{
    // Bound parser recursion. A decoded NUL could otherwise truncate an ID or field name.
    unsigned depth = 0;
    bool quoted = false;
    for (const char *p = body; *p; p++) {
        if (quoted && *p == '\\') {
            if (!p[1] || strncmp(p + 1, "u0000", 5) == 0) return NULL;
            p++;
        } else if (*p == '"') {
            quoted = !quoted;
        } else if (!quoted && (*p == '[' || *p == '{')) {
            if (++depth > 8) return NULL;
        } else if (!quoted && (*p == ']' || *p == '}')) {
            if (depth == 0) return NULL;
            depth--;
        }
    }
    return cJSON_ParseWithOpts(body, NULL, true);
}

static bool decode_command(const cJSON *object, erp_gateway_command_t *command)
{
    const char *id = cJSON_GetStringValue(unique_member(object, "id"));
    const char *expiry = cJSON_GetStringValue(unique_member(object, "expiresAt"));
    const cJSON *hold = unique_member(object, "holdMs");
    erp_gateway_command_t result = {0};
    if (!erp_gateway_valid_id(id) || !member_equals(object, "siteId", site_id) ||
        !member_equals(object, "mappingVersion", "E100") ||
        !cJSON_IsNumber(hold) || hold->valuedouble != 200 ||
        !read_coordinate(object, "row", 10, &result.row) ||
        !read_coordinate(object, "column", 4, &result.column) ||
        !parse_utc_ms(expiry, &result.expires_at_ms)) {
        return false;
    }
    memcpy(result.id, id, sizeof result.id);
    *command = result;
    return true;
}

static esp_err_t post(const char *suffix, const char *json, char response[RESPONSE_CAPACITY], int *status)
{
    char url[256];
    int size = snprintf(url, sizeof url, "%s/api/lockers/gateway/%s/%s", base_url, site_id, suffix);
    if (size < 0 || size >= (int)sizeof url) return ESP_ERR_INVALID_SIZE;
    esp_err_t error = network_manager_post(url, json, authorization, response, RESPONSE_CAPACITY, status);
    if (error != ESP_OK) return error;
    return *status == 200 ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

#if CONFIG_CAB_ETHERNET_ONLY
/* Only the worker polls. Keep a ticket across response loss, even across a
 * renewed ERP session. A reboot abandons an unobserved claim; no actuation is
 * reconstructed. Existing command UUID journal governs every physical send. */
static char poll_ticket[37];
static int64_t ticket_until, legacy_until, ticket_only_until;

static esp_err_t prepare_poll(int64_t now)
{
    if (poll_ticket[0] && now < ticket_until) return ESP_OK;
    uint8_t bytes[16];
    esp_err_t e = runtime_random_fill(bytes, sizeof bytes);
    if (e != ESP_OK) return e;
    bytes[6] = (bytes[6] & 15) | 0x40;
    bytes[8] = (bytes[8] & 63) | 0x80;

    int at = 0;
    const char *hex = "0123456789abcdef";
    for (size_t i = 0; i < sizeof bytes; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) poll_ticket[at++] = '-';
        poll_ticket[at++] = hex[bytes[i] >> 4];
        poll_ticket[at++] = hex[bytes[i] & 15];
    }
    poll_ticket[at] = 0;
    ticket_until = now + 17000000;
    return ESP_OK;
}
#endif

esp_err_t erp_gateway_poll(erp_gateway_command_t *command, bool *available)
{
    if (!configured) return ESP_ERR_INVALID_STATE;
    if (!command || !available) return ESP_ERR_INVALID_ARG;
    *available = false;
    memset(command, 0, sizeof *command);
    /* Wire client only: session/physical authorization belongs to ERP worker. */
    const uint32_t generation = network_manager_generation();
    char response[RESPONSE_CAPACITY];
    int status = 0;
    const char *body = "{}";
#if CONFIG_CAB_ETHERNET_ONLY
    int64_t now = esp_timer_get_time();
    bool ticketed = now >= legacy_until;
    bool reoffer = ticketed && now >= ticket_only_until;
    char ticket_body[96];
    if (ticketed) {
        esp_err_t prepared = prepare_poll(now);
        if (prepared != ESP_OK) return prepared;
    }
    esp_err_t error;
    for (;;) {
        if (ticketed) {
            snprintf(ticket_body, sizeof ticket_body, "{\"claimRequestId\":\"%s\"%s}",
                poll_ticket, reoffer ? ",\"retryUnacknowledged\":true" : "");
            body = ticket_body;
        } else {
            body = "{}";
        }
        error = post("poll", body, response, &status);
        if (!ticketed || error != ESP_ERR_INVALID_RESPONSE || status != 400) break;
        cJSON *rejection = parse_response(response);
        bool unsupported = member_equals(rejection, "error", "invalid_request");
        cJSON_Delete(rejection);
        if (!unsupported) break;
        /* A strict older decoder rejects the shape before claiming. Preserve
         * the ticket while negotiating R14; never downgrade ambiguous delivery. */
        if (reoffer) {
            reoffer = false;
            ticket_only_until = now + 60000000;
        } else {
            ticketed = false;
            legacy_until = now + 60000000;
            poll_ticket[0] = 0;
        }
    }
#else
    esp_err_t error = post("poll", body, response, &status);
#endif
    if (error != ESP_OK) return error;

    cJSON *document = parse_response(response);
    const cJSON *item = unique_member(document, "command");
    if (cJSON_IsNull(item) && network_manager_is_current(generation)) {
        error = ESP_OK;
    } else if (decode_command(item, command) && network_manager_is_current(generation)) {
        command->generation = generation;
        *available = true;
        error = ESP_OK;
    } else {
        error = ESP_ERR_INVALID_RESPONSE;
    }
    cJSON_Delete(document);
#if CONFIG_CAB_ETHERNET_ONLY
    if (!network_manager_finish_lease_retry(error == ESP_OK) && error == ESP_OK) {
        *available = false;
        memset(command, 0, sizeof *command);
        error = ESP_ERR_INVALID_STATE;
    }
    if (error == ESP_OK) poll_ticket[0] = 0;
#endif
    if (error != ESP_OK) network_manager_server_result(generation, false);
    return error;
}

esp_err_t erp_gateway_report(const char *id, erp_gateway_outcome_t outcome)
{
    static const char *const outcomes[] = {"accepted", "not_sent", "unknown"};
    if (!configured) return ESP_ERR_INVALID_STATE;
    if (!erp_gateway_valid_id(id) || (unsigned)outcome >= sizeof outcomes / sizeof outcomes[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    char suffix[sizeof "commands//result" + 36];
    char body[36];
    snprintf(suffix, sizeof suffix, "commands/%s/result", id);
    snprintf(body, sizeof body, "{\"outcome\":\"%s\"}", outcomes[outcome]);
    char response[RESPONSE_CAPACITY];
    int status = 0;
    esp_err_t error = post(suffix, body, response, &status);
    if (error != ESP_OK) return error;

    cJSON *document = parse_response(response);
    const cJSON *operation = unique_member(document, "operation");
    bool terminal = member_equals(operation, "status", "completed") ||
        member_equals(operation, "status", "failed") ||
        member_equals(operation, "status", "needs_review");
    bool received = terminal && member_equals(operation, "id", id);
    cJSON_Delete(document);
#if CONFIG_CAB_ETHERNET_ONLY
    received = network_manager_finish_lease_retry(received);
#endif
    return received ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

const char *erp_gateway_origin(void) { return configured ? base_url : NULL; }
const char *erp_gateway_authorization(void) { return configured ? authorization : NULL; }
esp_err_t erp_gateway_device_post(const char *operation, const char *json, char *response, unsigned capacity)
{
    return erp_gateway_device_post_via(operation, json, response, capacity, network_manager_post);
}
esp_err_t erp_gateway_device_post_via(const char *operation, const char *json, char *response, unsigned capacity, network_post_fn transport)
{
    if (!configured || !operation) return ESP_ERR_INVALID_STATE;
    for (const char *p = operation; *p; ++p) if (!ascii_alphanumeric(*p) && *p != '/' && *p != '-') return ESP_ERR_INVALID_ARG;
    char url[256];
    int n = snprintf(url, sizeof url, "%s/api/device/v1/%s", base_url, operation);
    if (n < 0 || n >= (int)sizeof url) return ESP_ERR_INVALID_SIZE;
    int status = 0;
    if (!transport) return ESP_ERR_INVALID_ARG;
    esp_err_t err = transport(url, json, authorization, response, capacity, &status);
    return err != ESP_OK ? err : status == 200 ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}
