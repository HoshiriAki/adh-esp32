#include "erp_gateway.h"
#include "network_manager.h"
#include "cJSON.h"
#include "config_store.h"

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

static bool valid_host_url(char *url)
{
    size_t length = strlen(url);
    if (length <= 8 || strncmp(url, "https://", 8) != 0) return false;
    if (url[length - 1] == '/') url[--length] = '\0';
    if (length <= 8) return false;
    for (const char *c = url + 8; *c; c++) {
        if (!ascii_alphanumeric(*c) && *c != '.' && *c != '-') return false;
    }
    return true;
}

static bool valid_site(const char *site)
{
    if (!*site) return false;
    for (const char *c = site; *c; c++) {
        if (!ascii_alphanumeric(*c) && *c != '-') return false;
    }
    return true;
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

    if (!valid_host_url(base_url) || !valid_site(site_id) || !authorization[7]) return ESP_ERR_INVALID_ARG;
    for (const unsigned char *c = (const unsigned char *)authorization + 7; *c; c++) {
        if (*c < 0x21 || *c > 0x7e) return ESP_ERR_INVALID_ARG;
    }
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

static esp_err_t post(const char *suffix, const char *json, char response[RESPONSE_CAPACITY])
{
    char url[256];
    int size = snprintf(url, sizeof url, "%s/api/lockers/gateway/%s/%s", base_url, site_id, suffix);
    if (size < 0 || size >= (int)sizeof url) return ESP_ERR_INVALID_SIZE;
    int status;
    esp_err_t error = network_manager_post(url, json, authorization, response, RESPONSE_CAPACITY, &status);
    if (error != ESP_OK) return error;
    return status == 200 ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t erp_gateway_poll(erp_gateway_command_t *command, bool *available)
{
    if (!configured) return ESP_ERR_INVALID_STATE;
    if (!command || !available) return ESP_ERR_INVALID_ARG;
    *available = false;
    memset(command, 0, sizeof *command);
    /* Wire client only: session/physical authorization belongs to ERP worker. */
    const uint32_t generation = network_manager_generation();
    char response[RESPONSE_CAPACITY];
    esp_err_t error = post("poll", "{}", response);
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
    esp_err_t error = post(suffix, body, response);
    if (error != ESP_OK) return error;

    cJSON *document = parse_response(response);
    const cJSON *operation = unique_member(document, "operation");
    bool terminal = member_equals(operation, "status", "completed") ||
        member_equals(operation, "status", "failed") ||
        member_equals(operation, "status", "needs_review");
    bool received = terminal && member_equals(operation, "id", id);
    cJSON_Delete(document);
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
