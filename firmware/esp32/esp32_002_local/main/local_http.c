#include "local_http.h"

#include "sdkconfig.h"

#if CONFIG_CAB_LOCAL_CONTROL_LAB

#include "adh_local.h"
#include "hx118_host.h"
#include "led_status.h"
#include "local_http_policy.h"
#include "wifi_link.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#if CONFIG_CAB_ETHERNET_W5500
#include <stdlib.h>
#endif

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char *TAG = "local_http";
extern const char local_control_html[] asm("_binary_local_control_html_start");

typedef struct {
    httpd_req_t *request;
    uint32_t id;
    uint8_t row;
    uint8_t column;
    local_http_lease_t lease;
} open_job_t;

typedef struct {
    uint32_t id;
    uint8_t row;
    uint8_t column;
    const char *result;
    bool ack;
} open_record_t;

static char maintenance_token[LOCAL_TOKEN_MAX + 1];
static local_http_lease_t maintenance_lease;
static httpd_handle_t server;
static QueueHandle_t open_jobs;
static SemaphoreHandle_t open_slot;
static TaskHandle_t open_worker_handle;
static uint32_t next_request_id;
static portMUX_TYPE record_lock = portMUX_INITIALIZER_UNLOCKED;
static open_record_t last_open;

static const char *json_bool(bool value)
{
    return value ? "true" : "false";
}

static bool socket_ipv4(const struct sockaddr_storage *address, uint32_t *value)
{
    if (address->ss_family == AF_INET) {
        const struct sockaddr_in *ipv4 = (const struct sockaddr_in *)address;
        *value = ipv4->sin_addr.s_addr;
        return true;
    }
#if CONFIG_LWIP_IPV6
    if (address->ss_family == AF_INET6) {
        const struct sockaddr_in6 *ipv6 = (const struct sockaddr_in6 *)address;
        if (IN6_IS_ADDR_V4MAPPED(&ipv6->sin6_addr)) {
            memcpy(value, ipv6->sin6_addr.s6_addr + 12, sizeof(*value));
            return true;
        }
    }
#endif
    return false;
}

static bool fd_on_sta_subnet(int socket_fd, const char *ip)
{
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t network;
    struct in_addr expected;
    if (sta == NULL || esp_netif_get_ip_info(sta, &network) != ESP_OK ||
        inet_pton(AF_INET, ip, &expected) != 1 || network.ip.addr != expected.s_addr ||
        network.netmask.addr == 0) {
        return false;
    }

    struct sockaddr_storage local = {0};
    struct sockaddr_storage peer = {0};
    socklen_t local_length = sizeof(local), peer_length = sizeof(peer);
    uint32_t local_ip, peer_ip;
    if (getsockname(socket_fd, (struct sockaddr *)&local, &local_length) != 0 ||
        getpeername(socket_fd, (struct sockaddr *)&peer, &peer_length) != 0 ||
        !socket_ipv4(&local, &local_ip) || !socket_ipv4(&peer, &peer_ip)) {
        return false;
    }
    return local_ip == network.ip.addr &&
           (peer_ip & network.netmask.addr) == (network.ip.addr & network.netmask.addr);
}

static bool socket_on_sta_subnet(httpd_req_t *request, const char *ip)
{
    return fd_on_sta_subnet(httpd_req_to_sockfd(request), ip);
}

#if CONFIG_CAB_ETHERNET_W5500
/* ESP-IDF's listener remains ANY. open_fn runs AFTER accept but BEFORE HTTP
 * parsing: reject a non-STA endpoint, then bind the accepted fd to STA. This is
 * not a SYN firewall; TCP and data may already be queued before this callback.
 * Existing per-request subnet/origin/token/lease checks remain authoritative. */
static esp_err_t sta_socket_open(httpd_handle_t handle, int fd)
{
    uint32_t epoch = wifi_link_session();
    char ip[INET_ADDRSTRLEN];
    struct ifreq interface = {0};
    if (!epoch || !wifi_link_get_ip(ip, sizeof ip) || !fd_on_sta_subnet(fd, ip) ||
        wifi_link_get_ifname(interface.ifr_name, sizeof interface.ifr_name) != ESP_OK ||
        setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &interface, sizeof interface) != 0 ||
        !fd_on_sta_subnet(fd, ip) || epoch != wifi_link_session()) return ESP_FAIL;
    uint32_t *accepted_epoch = malloc(sizeof *accepted_epoch);
    if (!accepted_epoch) return ESP_ERR_NO_MEM;
    *accepted_epoch = epoch;
    /* Public SDK session context is released on socket close, including stop. */
    httpd_sess_set_ctx(handle, fd, accepted_epoch, free);
    return ESP_OK;
}
#endif

static bool request_is_same_origin(httpd_req_t *request, const char *ip)
{
    char host[sizeof("255.255.255.255:80")];
    char origin[sizeof("http://255.255.255.255:80")];
    char fetch_site[sizeof("same-origin")];

    if (httpd_req_get_hdr_value_str(request, "Host", host, sizeof(host)) != ESP_OK) {
        return false;
    }
    esp_err_t origin_result = httpd_req_get_hdr_value_str(request, "Origin", origin, sizeof(origin));
    if (origin_result != ESP_OK && origin_result != ESP_ERR_NOT_FOUND) {
        return false;
    }

    esp_err_t fetch_result = httpd_req_get_hdr_value_str(request, "Sec-Fetch-Site",
                                                        fetch_site, sizeof(fetch_site));
    if (fetch_result != ESP_ERR_NOT_FOUND &&
        (fetch_result != ESP_OK ||
         (strcmp(fetch_site, "none") != 0 && strcmp(fetch_site, "same-origin") != 0))) {
        return false;
    }
    return local_http_same_origin(ip, host, origin_result == ESP_OK ? origin : NULL);
}

static void add_response_headers(httpd_req_t *request)
{
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(request, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(request, "Referrer-Policy", "no-referrer");
}

static esp_err_t json_response(httpd_req_t *request, const char *status, const char *body)
{
    add_response_headers(request);
    if (strcmp(status, "401 Unauthorized") == 0) {
        httpd_resp_set_hdr(request, "WWW-Authenticate", "Bearer realm=\"ADH814E Maintenance\"");
    }
    httpd_resp_set_status(request, status);
    httpd_resp_set_type(request, HTTPD_TYPE_JSON);
    return httpd_resp_sendstr(request, body);
}

static esp_err_t request_error(httpd_req_t *request, uint32_t id, const char *status,
                               const char *result)
{
    char body[112];
    snprintf(body, sizeof(body), "{\"request_id\":%" PRIu32 ",\"result\":\"%s\"}", id, result);
    ESP_LOGI(TAG, "request_id=%" PRIu32 " %s result=%s", id,
             request->method == HTTP_POST ? "POST /api/v1/locker/open" : "GET", result);

    return json_response(request, status, body);
}

static bool check_request(httpd_req_t *request, uint32_t id, bool authenticated,
                          char ip[INET_ADDRSTRLEN], esp_err_t *reply)
{
    uint32_t network = wifi_link_session();
    if (network == 0 || !wifi_link_get_ip(ip, INET_ADDRSTRLEN) || network != wifi_link_session()) {
        *reply = request_error(request, id, "503 Service Unavailable", "wifi_offline");
        return false;
    }
#if CONFIG_CAB_ETHERNET_W5500
    const uint32_t *accepted_epoch = httpd_sess_get_ctx(request->handle, httpd_req_to_sockfd(request));
    if (!accepted_epoch || *accepted_epoch != network) {
        *reply = request_error(request, id, "503 Service Unavailable", "wifi_offline");
        return false;
    }
#endif
    if (!socket_on_sta_subnet(request, ip) || !request_is_same_origin(request, ip) ||
        network != wifi_link_session()) {
        *reply = request_error(request, id, "403 Forbidden", "origin_not_allowed");
        return false;
    }
    if (!authenticated) {
        return true;
    }

    char authorization[sizeof("Bearer ") + LOCAL_TOKEN_MAX];
    bool authorized = httpd_req_get_hdr_value_str(request, "Authorization", authorization,
                                                 sizeof(authorization)) == ESP_OK &&
                      local_http_bearer_matches(maintenance_token, authorization);
    if (!authorized) {
        *reply = request_error(request, id, "401 Unauthorized", "unauthorized");
        return false;
    }

    char renewal[sizeof("start")];
    bool renew = request->method == HTTP_GET &&
                 httpd_req_get_hdr_value_str(request, "X-Maintenance-Session",
                                             renewal, sizeof(renewal)) == ESP_OK &&
                 strcmp(renewal, "start") == 0;
    if (!local_http_lease_authorize(&maintenance_lease, network, esp_timer_get_time(), renew)) {
        *reply = request_error(request, id, "401 Unauthorized", "session_expired");
        return false;
    }
    return true;
}

static esp_err_t page_get(httpd_req_t *request)
{
    uint32_t id = ++next_request_id;
    char ip[INET_ADDRSTRLEN];
    esp_err_t reply;
    if (!check_request(request, id, false, ip, &reply)) {
        return reply;
    }

    led_status_post(LED_HTTP_ACCESS);
    ESP_LOGI(TAG, "request_id=%" PRIu32 " GET /", id);
    add_response_headers(request);
    httpd_resp_set_hdr(request, "Content-Security-Policy",
                       "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                       "connect-src 'self'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'");
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    return httpd_resp_sendstr(request, local_control_html);
}

static esp_err_t status_get(httpd_req_t *request)
{
    uint32_t id = ++next_request_id;
    char ip[INET_ADDRSTRLEN];
    esp_err_t reply;
    if (!check_request(request, id, true, ip, &reply)) {
        return reply;
    }

    bool usb_connected = hx118_host_connected();
    adh_local_status_t adh;
    adh_local_status(&adh);
    open_record_t last;
    portENTER_CRITICAL(&record_lock);
    last = last_open;
    portEXIT_CRITICAL(&record_lock);

    char recent[150] = "null";
    if (last.result != NULL) {
        snprintf(recent, sizeof(recent),
                 "{\"request_id\":%" PRIu32 ",\"row\":%u,\"column\":%u,"
                 "\"result\":\"%s\",\"controller_ack\":%s}",
                 last.id, (unsigned int)last.row, (unsigned int)last.column,
                 last.result, json_bool(last.ack));
    }

    hx118_probe_status_t usb_probe;
    char probe[300] = "null";
    if (hx118_host_probe_status(&usb_probe)) {
        // The interface text is built only from formatted descriptor numbers.
        snprintf(probe, sizeof(probe),
                 "{\"expected\":\"%04X:%04X\",\"seen\":%s,\"last\":\"%04X:%04X\",\"interfaces\":\"%s\"}",
                 usb_probe.expected_vid, usb_probe.expected_pid, json_bool(usb_probe.seen),
                 usb_probe.last_vid, usb_probe.last_pid, usb_probe.interfaces);
    }

    int64_t remaining_us = maintenance_lease.expires_us - esp_timer_get_time();
    char body[960];
    snprintf(body, sizeof(body),
             "{\"request_id\":%" PRIu32 ",\"wifi\":{\"connected\":true,\"ip\":\"%s\"},"
             "\"hx118\":{\"connected\":%s,\"probe\":%s},\"adh\":{\"online\":%s,\"qualified\":%s,"
             "\"fw_version\":%u,\"model_code\":%u,\"capability\":%u},"
             "\"busy\":%s,\"session_remaining_ms\":%" PRIi64 ",\"last_open\":%s}",
             id, ip, json_bool(usb_connected), probe, json_bool(usb_connected && adh.online),
             json_bool(usb_connected && adh.qualified), (unsigned int)adh.fw_version,
             (unsigned int)adh.model_code, (unsigned int)adh.capability,
             json_bool(adh.busy || uxSemaphoreGetCount(open_slot) == 0),
             remaining_us > 0 ? remaining_us / 1000 : (int64_t)0, recent);
    led_status_post(LED_HTTP_ACCESS);
    ESP_LOGI(TAG, "request_id=%" PRIu32 " GET /api/v1/status", id);
    return json_response(request, "200 OK", body);
}

static bool is_json_request(httpd_req_t *request)
{
    char type[sizeof("application/json; charset=utf-8")];
    return httpd_req_get_hdr_value_str(request, "Content-Type", type, sizeof(type)) == ESP_OK &&
           (strcasecmp(type, "application/json") == 0 ||
            strcasecmp(type, "application/json; charset=utf-8") == 0);
}

/* Close the connection when rejecting headers, so unread request bytes cannot stall
 * the HTTP task or become a second request on that socket. */
static esp_err_t reject_open(httpd_req_t *request, uint32_t id, const char *status, const char *result)
{
    request_error(request, id, status, result);
    return ESP_FAIL;
}

static esp_err_t open_post(httpd_req_t *request)
{
    uint32_t id = ++next_request_id;
    char ip[INET_ADDRSTRLEN];
    esp_err_t reply;
    httpd_resp_set_hdr(request, "Connection", "close");
    bool valid_size = request->content_len > 0 && request->content_len <= LOCAL_OPEN_BODY_MAX;
    // Read the bounded body before sending a rejection. Closing a socket with
    // unread bytes can reset the connection before the caller sees the status.
    char body[LOCAL_OPEN_BODY_MAX];
    size_t length = 0;
    while (valid_size && length < request->content_len) {
        int read = httpd_req_recv(request, body + length, request->content_len - length);
        if (read <= 0) {
            return reject_open(request, id, "400 Bad Request", "invalid_coordinate");
        }
        length += (size_t)read;
    }
    if (!check_request(request, id, true, ip, &reply)) {
        return ESP_FAIL;
    }
    if (!valid_size) {
        return reject_open(request, id, "400 Bad Request", "invalid_coordinate");
    }
    if (strcmp(request->uri, "/api/v1/locker/open") != 0) {
        return reject_open(request, id, "400 Bad Request", "invalid_coordinate");
    }
    if (!is_json_request(request)) {
        return reject_open(request, id, "415 Unsupported Media Type", "invalid_content_type");
    }
    if (xSemaphoreTake(open_slot, 0) != pdTRUE) {
        return reject_open(request, id, "409 Conflict", "busy");
    }

    open_job_t job = {.id = id, .lease = maintenance_lease};
    if (!local_http_coordinates(body, length, &job.row, &job.column)) {
        xSemaphoreGive(open_slot);
        return reject_open(request, id, "400 Bad Request", "invalid_coordinate");
    }
    if (httpd_req_async_handler_begin(request, &job.request) != ESP_OK) {
        xSemaphoreGive(open_slot);
        return reject_open(request, id, "503 Service Unavailable", "not_sent");
    }

    led_status_post(LED_HTTP_ACCESS);
    // The reservation above ensures the single worker's queue is empty at admission.
    if (xQueueSend(open_jobs, &job, 0) != pdTRUE) {
        httpd_req_async_handler_complete(job.request);
        xSemaphoreGive(open_slot);
        return reject_open(request, id, "503 Service Unavailable", "not_sent");
    }
    return ESP_OK;
}

static bool open_lease_active(const void *ctx)
{
    const open_job_t *job = ctx;
    return local_http_lease_active(&job->lease, wifi_link_session(), esp_timer_get_time());
}

static void run_open_job(const open_job_t *job)
{
    const char *result = "not_sent";
    const char *status = "503 Service Unavailable";
    bool ack = false;
    adh_open_result_t outcome = ADH_OPEN_NOT_SENT;
    if (open_lease_active(job)) {
        outcome = adh_open_e100_if(job->row, job->column, open_lease_active, job);
    }
    switch (outcome) {
        case ADH_OPEN_ACCEPTED:
            result = "accepted";
            status = "200 OK";
            ack = true;
            break;
        case ADH_OPEN_REJECTED:
            result = "rejected";
            status = "422 Unprocessable Content";
            break;
        case ADH_OPEN_UNKNOWN:
            result = "unknown";
            status = "504 Gateway Timeout";
            break;
        case ADH_OPEN_BUSY:
            result = "busy";
            status = "409 Conflict";
            break;
        case ADH_OPEN_NOT_SENT:
            if (!open_lease_active(job)) {
                result = "session_expired";
                status = "401 Unauthorized";
            } else {
                adh_local_status_t adh;
                adh_local_status(&adh);
                if (adh.online && !adh.qualified) {
                    result = "device_not_qualified";
                    status = "409 Conflict";
                }
            }
            break;
    }

    open_record_t record = {
        .id = job->id, .row = job->row, .column = job->column, .result = result, .ack = ack,
    };
    portENTER_CRITICAL(&record_lock);
    last_open = record;
    portEXIT_CRITICAL(&record_lock);

    char body[180];
    snprintf(body, sizeof(body),
             "{\"request_id\":%" PRIu32 ",\"row\":%u,\"column\":%u,\"result\":\"%s\","
             "\"controller_ack\":%s,\"physical_door_confirmed\":false}",
             job->id, (unsigned int)job->row, (unsigned int)job->column, result, json_bool(ack));
    ESP_LOGI(TAG, "request_id=%" PRIu32 " POST /api/v1/locker/open (%u,%u) result=%s", job->id,
             (unsigned int)job->row, (unsigned int)job->column, result);

    if (json_response(job->request, status, body) != ESP_OK) {
        ESP_LOGW(TAG, "request_id=%" PRIu32 " result delivery failed", job->id);
    }
}

static void open_worker(void *arg)
{
    (void)arg;
    open_job_t job;
    while (true) {
        if (xQueueReceive(open_jobs, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        run_open_job(&job);
        // Deliver one result on this connection without processing further pipelined bytes.
        shutdown(httpd_req_to_sockfd(job.request), SHUT_RDWR);
        if (httpd_req_async_handler_complete(job.request) != ESP_OK) {
            ESP_LOGW(TAG, "request_id=%" PRIu32 " async completion notification failed", job.id);
        }
        xSemaphoreGive(open_slot);
    }
}

esp_err_t local_http_start(const char *token)
{
    if (server != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!local_http_token_valid(token)) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Retain exactly one idle worker across provisioning windows. Never delete
     * a task that could still own a physical operation or an async response. */
    bool created = open_worker_handle == NULL;
    if (created) {
        open_jobs = xQueueCreate(1, sizeof(open_job_t));
        open_slot = xSemaphoreCreateBinary();
        if (open_jobs && open_slot && xTaskCreate(open_worker, "local_open", 4096, NULL, 4, &open_worker_handle) == pdPASS)
            xSemaphoreGive(open_slot);
    }
    esp_err_t result = ESP_ERR_NO_MEM;
    if (open_jobs != NULL && open_slot != NULL && open_worker_handle != NULL) {
        memcpy(maintenance_token, token, strlen(token) + 1);

        httpd_config_t config = HTTPD_DEFAULT_CONFIG();
        // Status formatting shares this stack with the lwIP send path under USB load.
        config.stack_size = 6144;
        config.max_open_sockets = 4;
        config.max_uri_handlers = 3;
        config.recv_wait_timeout = 2;
        config.send_wait_timeout = 2;
        config.lru_purge_enable = true;
#if CONFIG_CAB_ETHERNET_W5500
        config.open_fn = sta_socket_open;
#endif
        result = httpd_start(&server, &config);
    }
    if (result == ESP_OK) {
        const httpd_uri_t routes[] = {
            {.uri = "/", .method = HTTP_GET, .handler = page_get},
            {.uri = "/api/v1/status", .method = HTTP_GET, .handler = status_get},
            {.uri = "/api/v1/locker/open", .method = HTTP_POST, .handler = open_post},
        };
        for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); ++i) {
            result = httpd_register_uri_handler(server, &routes[i]);
            if (result != ESP_OK) {
                break;
            }
        }
        if (result == ESP_OK) {
            return ESP_OK;
        }
        httpd_stop(server);
        server = NULL;
    }

    if (created) {
        if (open_worker_handle) vTaskDelete(open_worker_handle);
        if (open_jobs) vQueueDelete(open_jobs);
        if (open_slot) vSemaphoreDelete(open_slot);
        open_worker_handle = NULL; open_jobs = NULL; open_slot = NULL;
    }
    memset(maintenance_token, 0, sizeof(maintenance_token));
    return result;
}

esp_err_t local_http_stop(void)
{
    /* Drain asynchronous jobs BEFORE destroying their HTTP request/server.
     * Keep the admission slot held throughout stop: racing POSTs can only get
     * busy, never queue a new physical operation after the drain boundary. */
    if (open_slot && xSemaphoreTake(open_slot, pdMS_TO_TICKS(10000)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    esp_err_t error = server ? httpd_stop(server) : ESP_OK;
    if (error == ESP_OK) server = NULL;
    if (open_slot) xSemaphoreGive(open_slot);
    if (error != ESP_OK) return error;
    memset(maintenance_token, 0, sizeof maintenance_token);
    memset(&maintenance_lease, 0, sizeof maintenance_lease);
    return ESP_OK;
}

#else

esp_err_t local_http_start(const char *token)
{
    (void)token;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t local_http_stop(void) { return ESP_OK; }

#endif
