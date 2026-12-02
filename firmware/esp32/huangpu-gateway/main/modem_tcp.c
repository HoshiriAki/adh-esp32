#include "modem_tcp.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

enum { CHUNK_SIZE = 256, LINE_SIZE = 2 * CHUNK_SIZE + 80, MAX_TIMEOUT_MS = 180000 };
static const uart_port_t port_number = UART_NUM_2;
static const esp_err_t command_rejected = ESP_ERR_NOT_SUPPORTED;
static char line[LINE_SIZE];
static bool uart_ready;
static bool connected;
static bool peer_closed;
static bool stream_fault;

typedef int (*parse_reply_t)(const char *line, void *context);

static int64_t deadline_after(unsigned timeout_ms)
{
    return esp_timer_get_time() + (int64_t)timeout_ms * 1000;
}

static TickType_t wait_ticks(int64_t deadline)
{
    int64_t remaining_us = deadline - esp_timer_get_time();
    if (remaining_us <= 0) return 0;
    TickType_t ticks = pdMS_TO_TICKS((remaining_us + 999) / 1000);
    return ticks == 0 ? 1 : ticks;
}

static esp_err_t read_line(int64_t deadline)
{
    size_t used = 0;
    while (esp_timer_get_time() < deadline) {
        unsigned char ch;
        int count = uart_read_bytes(port_number, &ch, 1, wait_ticks(deadline));
        if (count < 0) return ESP_FAIL;
        if (count == 0) continue;
        if (ch == '\r') continue;
        if (ch == '\n') {
            if (used == 0) continue;
            line[used] = '\0';
            return ESP_OK;
        }
        if (ch < ' ' || ch > '~' || used + 1 >= sizeof line) return ESP_ERR_INVALID_RESPONSE;
        line[used++] = (char)ch;
    }
    return ESP_ERR_TIMEOUT;
}

static void observe_socket_event(const char *text)
{
    const char *const disconn = "+MIPURC: \"disconn\",0,";
    const char *const drop = "+MIPURC: \"drop\",0,";
    if (strncmp(text, disconn, strlen(disconn)) == 0) {
        peer_closed = strcmp(text + strlen(disconn), "1") == 0;
        if (!peer_closed) stream_fault = true;
    } else if (strncmp(text, drop, strlen(drop)) == 0) {
        stream_fault = true;
    }
}

static esp_err_t run(const char *command, int64_t deadline, parse_reply_t parse,
                    void *context, bool require_reply)
{
    if (esp_timer_get_time() >= deadline) return ESP_ERR_TIMEOUT;
    size_t size = strlen(command);
    if (uart_write_bytes(port_number, command, size) != (int)size ||
        uart_write_bytes(port_number, "\r", 1) != 1) return ESP_FAIL;
    bool ok = false;
    bool matched = false;
    while (!ok || (require_reply && !matched)) {
        esp_err_t result = read_line(deadline);
        if (result != ESP_OK) return result;
        observe_socket_event(line);
        if (strcmp(line, "OK") == 0) {
            ok = true;
        } else if (strcmp(line, "ERROR") == 0 || strncmp(line, "+CME ERROR", 10) == 0) {
            return command_rejected;
        } else if (parse) {
            int parsed = parse(line, context);
            if (parsed < 0 || (parsed && matched)) return ESP_ERR_INVALID_RESPONSE;
            if (parsed) matched = true;
        }
    }
    return ESP_OK;
}

static bool valid_host(const char *host)
{
    if (!host) return false;
    size_t len = strlen(host);
    if (len == 0 || len > 253 || host[0] == '.') return false;
    for (size_t i = 0; i < len; i++) {
        char ch = host[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '.' || ch == '-')) return false;
    }
    return true;
}

static int cached_state(const char *text, void *context)
{
    if (strncmp(text, "+MIPSTATE: 0,", 13) != 0) return 0;
    const char *state = strrchr(text, ',');
    if (!state) return -1;
    *(bool *)context = strcmp(state + 1, "\"INITIAL\"") == 0 || strcmp(state + 1, "\"CLOSED\"") == 0;
    return 1;
}

static int closed_event(const char *text, void *context)
{
    (void)context;
    return strcmp(text, "+MIPCLOSE: 0") == 0 || strcmp(text, "+MIPCLOSE: 0,0") == 0;
}

static esp_err_t ensure_closed(int64_t deadline)
{
    bool closed = false;
    esp_err_t error = run("AT+MIPSTATE=0", deadline, cached_state, &closed, true);
    if (error == ESP_OK && closed) return ESP_OK;
    // A command may be rejected if the peer released the socket concurrently.
    (void)run("AT+MIPCLOSE=0", deadline, closed_event, NULL, true);
    error = run("AT+MIPSTATE=0", deadline, cached_state, &closed, true);
    if (error != ESP_OK) return error;
    return closed ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static int opened_event(const char *text, void *context)
{
    (void)context;
    if (strncmp(text, "+MIPOPEN: 0,", 12) != 0) return 0;
    return strcmp(text + 12, "0") == 0 ? 1 : -1;
}

static int connected_state(const char *text, void *context)
{
    (void)context;
    if (strncmp(text, "+MIPSTATE: 0,", 13) != 0) return 0;
    const char *state = strrchr(text, ',');
    return state && strcmp(state + 1, "\"CONNECTED\"") == 0 ? 1 : -1;
}

esp_err_t modem_tcp_init(void)
{
    if (uart_ready) return ESP_OK;
    const uart_config_t config = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t error = uart_param_config(port_number, &config);
    if (error == ESP_OK) {
        error = uart_set_pin(port_number, CONFIG_CAB_MODEM_TX, CONFIG_CAB_MODEM_RX,
                             UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (error == ESP_OK) error = uart_driver_install(port_number, 2048, 0, 0, NULL, 0);
    if (error == ESP_OK) uart_ready = true;
    return error;
}

esp_err_t modem_tcp_connect(const char *host, uint16_t port, unsigned timeout_ms)
{
    if (!uart_ready || connected) return ESP_ERR_INVALID_STATE;
    if (!valid_host(host) || !port || !timeout_ms || timeout_ms > MAX_TIMEOUT_MS) return ESP_ERR_INVALID_ARG;
    int64_t deadline = deadline_after(timeout_ms);
    esp_err_t error = run("ATE0", deadline, NULL, NULL, false);
    if (error == ESP_OK) error = ensure_closed(deadline);
    if (error == ESP_OK) error = run("AT+MIPCFG=\"encoding\",0,1,1", deadline, NULL, NULL, false);
    if (error == ESP_OK) error = run("AT+MIPCFG=\"autofree\",0,1", deadline, NULL, NULL, false);
    if (error == ESP_OK) error = run("AT+MIPCFG=\"ssl\",0,0", deadline, NULL, NULL, false);
    if (error != ESP_OK) return error;
    int64_t remaining_us = deadline - esp_timer_get_time();
    if (remaining_us <= 0) return ESP_ERR_TIMEOUT;
    unsigned seconds = (unsigned)((remaining_us + 999999) / 1000000);
    char command[308];
    int length = snprintf(command, sizeof command, "AT+MIPOPEN=0,\"TCP\",\"%s\",%u,%u,2", host, (unsigned)port, seconds);
    if (length < 0 || length >= (int)sizeof command) return ESP_ERR_INVALID_SIZE;

    peer_closed = false;
    stream_fault = false;
    error = run(command, deadline, opened_event, NULL, true);
    if (error == ESP_OK) error = run("AT+MIPSTATE=0", deadline, connected_state, NULL, true);
    if (error != ESP_OK) return error;
    if (stream_fault || peer_closed) return ESP_ERR_INVALID_STATE;
    connected = true;
    return ESP_OK;
}

static bool read_number(const char **text, unsigned *number)
{
    const char *p = *text;
    if (*p < '0' || *p > '9') return false;
    unsigned n = 0;
    do {
        if (n > 65535 / 10 || n * 10 + (unsigned)(*p - '0') > 65535) return false;
        n = n * 10 + (unsigned)(*p++ - '0');
    } while (*p >= '0' && *p <= '9');
    *text = p;
    *number = n;
    return true;
}

static int send_count(const char *text, void *context)
{
    const char *const prefix = "+MIPSEND: 0,";
    if (strncmp(text, prefix, strlen(prefix)) != 0) return 0;
    text += strlen(prefix);
    unsigned count;
    return read_number(&text, &count) && *text == '\0' && count == *(const unsigned *)context ? 1 : -1;
}

int modem_tcp_send(const unsigned char *data, size_t len, unsigned timeout_ms)
{
    if (!connected || stream_fault || peer_closed || (!data && len) || timeout_ms > MAX_TIMEOUT_MS) return -1;
    if (!len) return 0;
    if (!timeout_ms) return -2;

    static const char hex[] = "0123456789ABCDEF";
    unsigned count = len > CHUNK_SIZE ? CHUNK_SIZE : (unsigned)len;
    char command[LINE_SIZE];
    int length = snprintf(command, sizeof command, "AT+MIPSEND=0,%u,\"", count);
    if (length < 0 || (size_t)length + 2 * count + 2 > sizeof command) return -1;
    char *next = command + length;
    for (unsigned i = 0; i < count; i++) {
        *next++ = hex[data[i] >> 4];
        *next++ = hex[data[i] & 15];
    }
    *next++ = '"';
    *next = '\0';
    if (run(command, deadline_after(timeout_ms), send_count, &count, true) != ESP_OK || stream_fault) {
        stream_fault = true;
        return -1;
    }
    return (int)count;
}

typedef struct {
    unsigned char *data;
    unsigned limit;
    unsigned count;
} receive_buffer_t;

static int nibble(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static int decode_read(const char *text, void *context)
{
    const char *const prefix = "+MIPRD: 0,";
    if (strncmp(text, prefix, strlen(prefix)) != 0) return 0;
    text += strlen(prefix);
    receive_buffer_t *buffer = context;
    unsigned unread, count;
    if (!read_number(&text, &unread) || *text++ != ',' || !read_number(&text, &count) ||
        count > buffer->limit) return -1;
    if (count == 0 && !*text) return 1;
    if (*text++ != ',') return -1;
    bool quoted = *text == '"';
    if (quoted) text++;
    if (strlen(text) != 2 * count + (unsigned)quoted || (quoted && text[2 * count] != '"')) return -1;
    for (unsigned i = 0; i < count; i++) {
        int hi = nibble(text[2 * i]), lo = nibble(text[2 * i + 1]);
        if (hi < 0 || lo < 0) return -1;
        buffer->data[i] = (unsigned char)(16 * hi + lo);
    }
    buffer->count = count;
    return 1;
}

int modem_tcp_receive(unsigned char *data, size_t len, unsigned timeout_ms)
{
    if (!connected || stream_fault || (!data && len) || timeout_ms > MAX_TIMEOUT_MS) return -1;
    if (!len) return 0;
    if (!timeout_ms) return -2;

    int64_t deadline = deadline_after(timeout_ms);
    receive_buffer_t buffer = {.data = data, .limit = len > CHUNK_SIZE ? CHUNK_SIZE : (unsigned)len};
    char command[32];
    snprintf(command, sizeof command, "AT+MIPRD=0,%u", buffer.limit);
    while (esp_timer_get_time() < deadline) {
        esp_err_t error = run(command, deadline, decode_read, &buffer, false);
        if (stream_fault || error != ESP_OK) {
            if (!stream_fault && peer_closed && error == command_rejected) return 0;
            stream_fault = true;
            return -1;
        }
        if (buffer.count) return (int)buffer.count;
        if (peer_closed) return 0;
        // Without a full command budget, preserve the stream for the next call.
        TickType_t delay = pdMS_TO_TICKS(50) + 1;
        if (wait_ticks(deadline) <= delay * 2) break;
        vTaskDelay(delay);
    }
    return -2;
}

void modem_tcp_close(void)
{
    if (!uart_ready) return;
    connected = false;
    (void)ensure_closed(deadline_after(1500));
}
