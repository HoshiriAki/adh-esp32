/* Real mbedTLS, ML307 AT parser, raw TLS stream and WSS over loopback.
 * Reuse the original ML307 UART-to-TCP emulator/cert/RNG platform stubs. */
#include "r1_wss_cell_emulator.h"
#include "r1_transport.h"
#include "r1_wss.h"

struct r1_transport { ml307_tls_stream_t *tls; };
static r1_transport_t test_stream;
static bool physical = true;
static bool physical_valid(void *ctx) { (void)ctx; return physical; }
esp_err_t r1_transport_open(network_transport_t route, const char *host, r1_transport_t **out)
{
    assert(route == NETWORK_CELLULAR && !strcmp(host, "localhost"));
    esp_err_t error = ml307_tls_stream_open(host, physical_valid, NULL, &test_stream.tls);
    if (error == ESP_OK) *out = &test_stream;
    return error;
}
bool r1_transport_valid(r1_transport_t *s) { return s && ml307_tls_valid(s->tls); }
int r1_transport_read(r1_transport_t *s, void *data, size_t n, int64_t deadline)
{
    return ml307_tls_stream_read(s->tls, data, n, deadline);
}
int r1_transport_write(r1_transport_t *s, const void *data, size_t n, int64_t deadline)
{
    return ml307_tls_stream_write(s->tls, data, n, deadline);
}
void r1_transport_close(r1_transport_t *s) { if (s) ml307_tls_close(s->tls); }

int main(int argc, char **argv)
{
    assert(psa_crypto_init() == PSA_SUCCESS);
    assert(argc == 3);
    port = atoi(argv[1]);
    bool verified = atoi(argv[2]) != 0;
    r1_wss_t *w = NULL;
    esp_err_t e = r1_wss_connect(NETWORK_CELLULAR, "https://localhost", &w);
    if (!verified) {
        assert(e != ESP_OK && !w && !leased && released == 1);
        puts("Cell WSS verifies original host before first request byte PASS");
        return 0;
    }
    assert(e == ESP_OK && w && leased);
    char msg[R1_WSS_MAX_JSON + 1];
    assert(r1_wss_receive(w, msg, sizeof msg) == 0 && leased && !sock.broken);
    assert(r1_wss_receive(w, msg, sizeof msg) == 0 && leased && !sock.broken);
    generation++; /* app route-generation change alone does not cut a raw lease */
    memset(msg, 'x', sizeof msg);
    msg[0] = msg[R1_WSS_MAX_JSON - 1] = '\"';
    assert(r1_wss_send(w, msg, R1_WSS_MAX_JSON) == ESP_OK);
    int n = 0;
    for (unsigned i = 0; i < 100 && !n; ++i) n = r1_wss_receive(w, msg, sizeof msg);
    assert(n == 4 && !strcmp(msg, "null"));
    physical = false;
    assert(r1_wss_receive(w, msg, sizeof msg) == -1);
    assert(r1_wss_send(w, "{}", 2) != ESP_OK);
    r1_wss_close(w);
    assert(!leased && !sock.broken && released == 1);
    puts("Cell WSS real TLS/AT cached reads, idle polling, max send, fragmented server ping/text and physical fence PASS");
    return 0;
}
