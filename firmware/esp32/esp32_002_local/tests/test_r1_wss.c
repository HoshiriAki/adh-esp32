/* Compile the actual common WSS codec against a byte-stream fake. */
#include "r1_transport.h"
#include "r1_wss.h"
#include "ml307_socket.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ACCEPT "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="
#define GOOD "HTTP/1.1 101 Switching Protocols\r\nConnection: keep-alive, uPgRaDe\r\nUpGrade: WebSocket\r\nSec-WebSocket-Accept: " ACCEPT "\r\nSec-WebSocket-Protocol: adh.v2\r\n"
static const char good[] = GOOD "\r\n";

struct r1_transport { network_transport_t route; };
static r1_transport_t stream;
static bool available, eof, open_fail, rng_fail, invalidate_after_read;
static int64_t clock_us;
static unsigned closed, opened, reads, writes, masks;
static size_t rx_n, rx_at, tx_n, read_limit, write_limit, fail_write_after;
static unsigned char inbound[16384], outbound[16384];

int64_t esp_timer_get_time(void) { return clock_us; }
esp_err_t runtime_random_fill(void *out, size_t n)
{
    if (rng_fail) return ESP_FAIL;
    if (n == 16) memcpy(out, "the sample nonce", 16);
    else { assert(n == 4); memset(out, (int)++masks, n); }
    return ESP_OK;
}
esp_err_t r1_transport_open(network_transport_t route, const char *host, r1_transport_t **out)
{
    assert(!strcmp(host, "device.example"));
    ++opened;
    if (open_fail) return ESP_FAIL;
    stream.route = route;
    *out = &stream;
    return ESP_OK;
}
bool r1_transport_valid(r1_transport_t *s) { return s == &stream && available; }
int r1_transport_read(r1_transport_t *s, void *buf, size_t n, int64_t deadline)
{
    assert(s == &stream && clock_us < deadline);
    ++reads;
    if (rx_at == rx_n) {
        if (eof) return -1;
        clock_us = deadline;
        return 0;
    }
    if (n > read_limit) n = read_limit;
    if (n > rx_n - rx_at) n = rx_n - rx_at;
    memcpy(buf, inbound + rx_at, n);
    rx_at += n;
    if (invalidate_after_read) available = false;
    return (int)n;
}
int r1_transport_write(r1_transport_t *s, const void *buf, size_t n, int64_t deadline)
{
    assert(s == &stream && clock_us < deadline);
    ++writes;
    if (tx_n >= fail_write_after) { clock_us = deadline; return -1; }
    if (n > write_limit) n = write_limit;
    assert(tx_n + n < sizeof outbound);
    memcpy(outbound + tx_n, buf, n);
    tx_n += n;
    return (int)n;
}
void r1_transport_close(r1_transport_t *s) { if (s) { assert(s == &stream); ++closed; } }

static void append(const void *p, size_t n)
{
    assert(rx_n + n < sizeof inbound);
    if (n) memcpy(inbound + rx_n, p, n);
    rx_n += n;
}
static void reset(const char *head)
{
    available = true;
    eof = open_fail = rng_fail = invalidate_after_read = false;
    clock_us = 1;
    closed = opened = reads = writes = masks = 0;
    rx_n = rx_at = tx_n = 0;
    read_limit = write_limit = fail_write_after = SIZE_MAX;
    append(head, strlen(head));
}
static r1_wss_t *connect_ok(network_transport_t route)
{
    r1_wss_t *w = NULL;
    static const char request[] = "GET /api/device/v2/link HTTP/1.1\r\nHost: device.example\r\n"
        "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: adh.v2\r\n\r\n";
    assert(r1_wss_connect(route, "https://device.example", &w) == ESP_OK);
    assert(w && stream.route == route && opened == 1 && closed == 0);
    assert(tx_n == sizeof request - 1 && !memcmp(outbound, request, tx_n));
    tx_n = 0;
    return w;
}
static void bad_upgrade(const char *head)
{
    reset(head);
    r1_wss_t *w = (r1_wss_t *)1;
    assert(r1_wss_connect(NETWORK_WIFI, "https://device.example", &w) != ESP_OK);
    assert(!w && opened == 1 && closed == 1);
}
static void server_frame(unsigned op, const void *payload, size_t n)
{
    unsigned char b[4] = {(unsigned char)op, (unsigned char)(n < 126 ? n : 126), (unsigned char)(n >> 8), (unsigned char)n};
    append(b, n < 126 ? 2 : 4);
    append(payload, n);
}
static size_t client_frame(size_t at, unsigned op, const void *payload, size_t n)
{
    assert(at + 6 <= tx_n && outbound[at] == op && (outbound[at + 1] & 128));
    size_t len = outbound[at + 1] & 127, h = 2;
    if (len == 126) { len = (outbound[at + 2] << 8) | outbound[at + 3]; h = 4; }
    assert(n == len && at + h + 4 + n <= tx_n);
    const unsigned char *p = payload, *mask = outbound + at + h;
    for (size_t i = 0; i < n; ++i) assert((outbound[at + h + 4 + i] ^ mask[i % 4]) == p[i]);
    return at + h + 4 + n;
}
static int receive(r1_wss_t *w, char *out, size_t cap)
{
    for (unsigned i = 0; i < 5000; ++i) {
        unsigned last_reads = reads;
        int r = r1_wss_receive(w, out, cap);
        assert(reads - last_reads <= 1);
        if (r != 0) return r;
    }
    assert(!"unbounded or incomplete receive");
    return -2;
}
static void malformed(const void *wire, size_t len, unsigned code)
{
    char text[R1_WSS_MAX_JSON + 1];
    reset(good);
    r1_wss_t *w = connect_ok(NETWORK_WIFI);
    append(wire, len);
    assert(receive(w, text, sizeof text) == -1 && !text[0]);
    const unsigned char body[] = {(unsigned char)(code >> 8), (unsigned char)code};
    assert(client_frame(0, 0x88, body, sizeof body) == tx_n);
    assert(r1_wss_receive(w, text, sizeof text) == -1);
    assert(r1_wss_send(w, "{}", 2) != ESP_OK);
    size_t ended = tx_n;
    r1_wss_close(w);
    assert(closed == 1 && ended == tx_n);
}

static void handshake(void)
{
    bad_upgrade("HTTP/1.1 301 Moved\r\nLocation: https://elsewhere.example\r\n\r\n");
    bad_upgrade("HTTP/1.1 101 X\r\nUpgrade: websocket\r\nConnection: upgrade\r\nSec-WebSocket-Accept: wrong\r\nSec-WebSocket-Protocol: adh.v2\r\n\r\n");
    bad_upgrade("HTTP/1.1 101 X\r\nUpgrade: websocket\r\nConnection: upgrade\r\nSec-WebSocket-Accept: " ACCEPT "\r\n\r\n");
    bad_upgrade("HTTP/1.1 101 X\r\nUpgrade: websocket\r\nConnection: upgrade\r\nSec-WebSocket-Accept: " ACCEPT "\r\nSec-WebSocket-Protocol: adh.v2, other\r\n\r\n");
    bad_upgrade(GOOD "Sec-WebSocket-Extensions: permessage-deflate\r\n\r\n");
    bad_upgrade(GOOD "Sec-WebSocket-Protocol: adh.v2\r\n\r\n");
    bad_upgrade(GOOD "Content-Length: 0\r\n\r\n");
    bad_upgrade(GOOD " Bad: fold\r\n\r\n");
    bad_upgrade(GOOD "X-Test : value\r\n\r\n");
    bad_upgrade(GOOD "\n");
    bad_upgrade(GOOD); /* no empty line; bounded upgrade timeout */
    char big_head[4900];
    memset(big_head, 'a', sizeof big_head);
    memcpy(big_head, GOOD, strlen(GOOD));
    size_t at = strlen(GOOD);
    for (unsigned i = 0; i < 7; ++i) {
        memcpy(big_head + at, "Foo: ", 5);
        memcpy(big_head + at + 610, "\r\n", 2);
        at += 612;
    }
    memcpy(big_head + at, "\r\n", 3);
    bad_upgrade(big_head);

    const char *invalid[] = {NULL, "http://device.example", "https://127.0.0.1", "https://device.example/",
      "https://device.example:443", "https://user@device.example", "https://device.example\r\nX:",
      "https://.device.example", "https://device..example", "https://device.example.", "https://device-.example"};
    reset(good);
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        r1_wss_t *w = (r1_wss_t *)1;
        assert(r1_wss_connect(NETWORK_WIFI, invalid[i], &w) != ESP_OK && !w);
    }
    assert(!opened && !tx_n);
    r1_wss_t *w = NULL;
    rng_fail = true;
    assert(r1_wss_connect(NETWORK_WIFI, "https://device.example", &w) != ESP_OK && !w && !opened);
    rng_fail = false; open_fail = true;
    assert(r1_wss_connect(NETWORK_WIFI, "https://device.example", &w) != ESP_OK && !w && !tx_n && opened == 1);
    reset(good); fail_write_after = 0;
    assert(r1_wss_connect(NETWORK_WIFI, "https://device.example", &w) != ESP_OK && !w && !tx_n && closed == 1);
}

static void duplex(void)
{
    char text[R1_WSS_MAX_JSON + 1];
    reset(good);
    server_frame(0x81, "{\"coalesced\":true}", 18);
    r1_wss_t *w = connect_ok(NETWORK_ETHERNET);
    assert(receive(w, text, sizeof text) == 18 && !strcmp(text, "{\"coalesced\":true}"));
    assert(r1_wss_receive(w, text, sizeof text) == 0 && !text[0]);
    r1_wss_close(w);

    reset(good); read_limit = 1; write_limit = 3;
    w = connect_ok(NETWORK_CELLULAR);
    server_frame(0x01, "\"\xf0\x9f", 3);
    server_frame(0x89, "ping", 4);
    server_frame(0x8a, "unsolicited", 11);
    server_frame(0x80, "\x92\xa9\"", 3);
    server_frame(0x81, "false", 5);
    assert(receive(w, text, sizeof text) == 6 && !memcmp(text, "\"\xf0\x9f\x92\xa9\"", 6));
    size_t at = client_frame(0, 0x8a, "ping", 4);
    assert(at == tx_n && masks == 1);
    assert(receive(w, text, sizeof text) == 5 && !strcmp(text, "false"));
    assert(r1_wss_send(w, "[1, -4.2e+3]", 12) == ESP_OK);
    at = client_frame(at, 0x81, "[1, -4.2e+3]", 12);
    assert(at == tx_n && masks == 2);
    const unsigned char body[] = {3, 232, 'B', 'y', 'e'};
    server_frame(0x88, body, sizeof body);
    assert(receive(w, text, sizeof text) == -1);
    assert(client_frame(at, 0x88, body, sizeof body) == tx_n);
    r1_wss_close(w);

    reset(good); write_limit = 11;
    w = connect_ok(NETWORK_WIFI);
    memset(text, 'x', sizeof text);
    text[0] = text[R1_WSS_MAX_JSON - 1] = '"';
    text[R1_WSS_MAX_JSON] = 0;
    server_frame(0x81, text, R1_WSS_MAX_JSON);
    assert(receive(w, text, sizeof text) == R1_WSS_MAX_JSON && text[R1_WSS_MAX_JSON] == 0);
    assert(r1_wss_send(w, text, R1_WSS_MAX_JSON) == ESP_OK);
    assert(client_frame(0, 0x81, text, R1_WSS_MAX_JSON) == tx_n);
    assert(r1_wss_send(w, text, R1_WSS_MAX_JSON + 1) != ESP_OK);
    assert(r1_wss_send(w, "1.", 2) != ESP_OK);
    assert(r1_wss_send(w, "\"\\ud800\"", 8) != ESP_OK);
    assert(r1_wss_send(w, "\"\\u0000\"", 8) != ESP_OK);
    assert(r1_wss_send(w, "{\"a\":01}", 8) != ESP_OK);
    assert(r1_wss_send(w, "1e+", 3) != ESP_OK);
    assert(r1_wss_send(w, "\"\\ud83d\\udca9\"", 14) == ESP_OK);
    r1_wss_close(w);
}

static void rejected(void)
{
    const unsigned char masked[] = {0x81, 0x80}, reserved[] = {0xc1, 0}, cont[] = {0x80, 0};
    const unsigned char invalid_type[] = {0x82, 0}, long_ping[] = {0x89, 126};
    const unsigned char short_len[] = {0x81, 126, 0, 1}, over[] = {0x81, 126, 16, 1};
    const unsigned char huge[] = {0x81, 127, 0x80}, split_ping[] = {0x09, 0};
    const unsigned char bad_close[] = {0x88, 2, 3, 237}, short_close[] = {0x88, 1, 3};
    const unsigned char bad_reason[] = {0x88, 3, 3, 232, 0xff};
    const unsigned char bad_utf[] = {0x81, 4, '"', 0xc0, 0x80, '"'};
    const unsigned char partial_utf[] = {0x81, 3, '"', 0xe6, '"'};
    const unsigned char bad_json[] = {0x81, 3, '0', '0', '1'};
    const unsigned char empty[] = {0x81, 0};
    malformed(masked, sizeof masked, 1002);
    malformed(reserved, sizeof reserved, 1002);
    malformed(cont, sizeof cont, 1002);
    malformed(invalid_type, sizeof invalid_type, 1002);
    malformed(short_len, sizeof short_len, 1002);
    malformed(over, sizeof over, 1009);
    malformed(huge, sizeof huge, 1009);
    malformed(long_ping, sizeof long_ping, 1002);
    malformed(split_ping, sizeof split_ping, 1002);
    malformed(bad_close, sizeof bad_close, 1002);
    malformed(short_close, sizeof short_close, 1002);
    malformed(bad_reason, sizeof bad_reason, 1007);
    malformed(bad_utf, sizeof bad_utf, 1007);
    malformed(partial_utf, sizeof partial_utf, 1007);
    malformed(bad_json, sizeof bad_json, 1007);
    malformed(empty, sizeof empty, 1007);
    char depth[36]; depth[0] = (char)0x81; depth[1] = 34;
    memset(depth + 2, '[', 17); memset(depth + 19, ']', 17);
    malformed(depth, sizeof depth, 1007);

    unsigned char fragments[34] = {1, 0};
    for (unsigned i = 2; i < sizeof fragments; ++i) fragments[i] = 0;
    malformed(fragments, sizeof fragments, 1009);
    const unsigned char conflicting[] = {1, 0, 0x81, 0};
    malformed(conflicting, sizeof conflicting, 1002);

    char out[R1_WSS_MAX_JSON + 1], multiframe[4096];
    memset(multiframe, 'x', sizeof multiframe);
    reset(good);
    r1_wss_t *w = connect_ok(NETWORK_ETHERNET);
    server_frame(0x01, multiframe, sizeof multiframe);
    server_frame(0x80, "x", 1);
    assert(receive(w, out, sizeof out) == -1 && !out[0]);
    r1_wss_close(w);

    reset(good);
    w = connect_ok(NETWORK_WIFI);
    server_frame(0x81, "{}", 2);
    assert(receive(w, out, 2) == -1 && !out[0]);
    r1_wss_close(w);
}

static void fault_boundaries(void)
{
    char text[R1_WSS_MAX_JSON + 1];
    unsigned char first = 0x81;
    reset(good);
    r1_wss_t *w = connect_ok(NETWORK_WIFI);
    append(&first, 1);
    assert(r1_wss_receive(w, text, sizeof text) == 0);
    assert(r1_wss_receive(w, text, sizeof text) == 0);
    clock_us += 12000000;
    assert(r1_wss_receive(w, text, sizeof text) == -1);
    r1_wss_close(w);

    reset(good);
    w = connect_ok(NETWORK_CELLULAR);
    server_frame(0x01, "[", 1);
    assert(r1_wss_receive(w, text, sizeof text) == 0);
    clock_us += 26000000;
    server_frame(0x80, "]", 1);
    assert(r1_wss_receive(w, text, sizeof text) == -1);
    r1_wss_close(w);

    reset(good);
    w = connect_ok(NETWORK_WIFI);
    append(&first, 1); eof = true;
    assert(r1_wss_receive(w, text, sizeof text) == 0);
    assert(r1_wss_receive(w, text, sizeof text) == -1 && !tx_n);
    r1_wss_close(w);

    reset(good);
    w = connect_ok(NETWORK_ETHERNET);
    server_frame(0x81, "{}", 2); invalidate_after_read = true;
    assert(r1_wss_receive(w, text, sizeof text) == -1 && !tx_n);
    r1_wss_close(w);

    reset(good);
    w = connect_ok(NETWORK_CELLULAR);
    fail_write_after = 2; write_limit = 2;
    assert(r1_wss_send(w, "{}", 2) != ESP_OK);
    assert(r1_wss_send(w, "{}", 2) != ESP_OK && tx_n == 2);
    r1_wss_close(w);
    assert(tx_n == 2 && closed == 1);
}
struct uart_fake {
    const char *line;
    char command[64];
    size_t used;
    int64_t now;
};
static int uart_write(void *ctx, const void *data, size_t len)
{
    struct uart_fake *u = ctx;
    assert(len < sizeof u->command - u->used);
    memcpy(u->command + u->used, data, len);
    u->used += len;
    return (int)len;
}
static int uart_read(void *ctx, void *data, size_t len, unsigned delay)
{
    struct uart_fake *u = ctx;
    assert(len == 1);
    if (!*u->line) { u->now += delay; return 0; }
    *(char *)data = *u->line++;
    return 1;
}
static int64_t uart_now(void *ctx) { return ((struct uart_fake *)ctx)->now; }
static void socket_poll(void)
{
    struct uart_fake u = {.line = "OK\r\n", .now = 1};
    ml307_socket_io_t io = {.ctx = &u, .read = uart_read, .write = uart_write, .now = uart_now};
    ml307_socket_t s;
    ml307_socket_init(&s, &io);
    s.connected = true;
    unsigned char data[3];
    assert(ml307_socket_poll(&s, data, sizeof data, 1) == 0 && !u.used);
    assert(ml307_socket_poll(&s, data, sizeof data, 100) == 0 && s.connected && !s.broken);
    assert(!strcmp(u.command, "AT+MIPRD=0,3\r\n"));
    u.used = 0;
    u.line = "+MIPURC: \"disconn\",0,1\r\n+MIPRD: 0,0,3,00AFFF\r\nOK\r\n";
    assert(ml307_socket_poll(&s, data, sizeof data, 100) == 3 && s.peer_closed && !s.broken);
    assert(data[0] == 0 && data[1] == 0xaf && data[2] == 0xff);
    u.used = 0; u.line = "OK\r\n";
    assert(ml307_socket_poll(&s, data, sizeof data, 100) == -1 && s.broken);
    ml307_socket_init(&s, &io); s.connected = true;
    u.used = 0; u.line = "+MIPRD: 0,0,1,AA\r\n"; /* received bytes without terminal */
    assert(ml307_socket_poll(&s, data, sizeof data, 100) == -1 && s.broken && u.now >= 100 && u.now < 150);
}
int main(void)
{
    handshake(); duplex(); rejected(); fault_boundaries(); socket_poll();
    puts("production WSS upgrade, bounded partial reads, framing, JSON/UTF-8, application write, EOF and modem poll PASS");
    return 0;
}
