/* Real socket server fixture: production portal C runs unchanged under HOST_TEST.
 * This is not a text policy/regex test. Config validator is the only module stub. */
#include "provision_portal.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

static atomic_int submitted, cancelled, rescanned;
static config_setup_candidate_t saved;
esp_err_t config_store_setup_validate(const config_setup_candidate_t *c) {
    if (!*c->ssid || strlen(c->ssid) > 32 || strlen(c->password) < 8 || strlen(c->password) > 63 ||
        strncmp(c->origin, "https://", 8) || !*c->site || strlen(c->site) > 32 ||
        strlen(c->access_key) < 32 || strlen(c->access_key) > 192) return ESP_ERR_INVALID_ARG;
    return ESP_OK;
}
static esp_err_t status(void *ctx, char *out, size_t cap) {
    (void)ctx;
    snprintf(out, cap, "{\"revision\":1,\"identity_ready\":true,\"device_id\":\"D1\",\"model\":\"M1\",\"hw_rev\":\"1\",\"origin\":\"https://server.example\",\"site\":\"s1\",\"state\":\"idle\",\"error\":\"\",\"checks\":{\"wifi\":\"not_run\",\"dns\":\"not_run\",\"tls\":\"not_run\",\"auth\":\"not_run\",\"bootstrap\":\"not_run\",\"ready\":\"not_run\"}}");
    return ESP_OK;
}
static esp_err_t scan(void *ctx, char *out, size_t cap) {
    (void)ctx;
    snprintf(out, cap, "{\"networks\":[{\"ssid\":\"<img src=x onerror=alert(1)>\",\"rssi\":-42,\"auth\":\"WPA2\"}]}");
    return ESP_OK;
}
static esp_err_t submit(void *ctx, const config_setup_candidate_t *c) { (void)ctx; saved = *c; atomic_fetch_add(&submitted, 1); return ESP_OK; }
static esp_err_t cancel(void *ctx) { (void)ctx; atomic_fetch_add(&cancelled, 1); return ESP_OK; }
static esp_err_t rescan(void *ctx) { (void)ctx; atomic_fetch_add(&rescanned, 1); return ESP_OK; }
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    provision_portal_ops_t ops = {.status=status, .scan=scan, .submit=submit, .cancel=cancel, .rescan=rescan, .preverify=submit};
    char token[65]; memset(token, 'a', 64); token[64] = 0;
    if (provision_portal_test_ports((unsigned)atoi(argv[1]), (unsigned)atoi(argv[2])) ||
        provision_portal_start("0.0.0.0", token, &ops) != ESP_ERR_INVALID_ARG ||
        provision_portal_start("127.0.0.1", "short", &ops) != ESP_ERR_INVALID_ARG) return 3;
    /* Real partial-start failure: DNS bind busy after TCP successfully bound.
     * A subsequent start must recover the TCP port and all lifecycle resources. */
    int busy = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {.sin_family=AF_INET, .sin_port=htons((unsigned short)atoi(argv[2]))};
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (busy < 0 || bind(busy, (struct sockaddr *)&a, sizeof a) ||
        provision_portal_start("127.0.0.1", token, &ops) != ESP_FAIL) return 6;
    close(busy);
    if (provision_portal_start("127.0.0.1", token, &ops) != ESP_OK ||
        provision_portal_start("127.0.0.1", token, &ops) != ESP_ERR_INVALID_STATE) return 3;
    puts("READY"); fflush(stdout);
    char cmd[40];
    while (fgets(cmd, sizeof cmd, stdin)) {
        if (!strncmp(cmd, "stats", 5)) printf("%d %d %d\n", atomic_load(&submitted), atomic_load(&cancelled), atomic_load(&rescanned));
        else if (!strncmp(cmd, "restart", 7)) {
            if (provision_portal_stop() != ESP_OK || provision_portal_stop() != ESP_OK ||
                provision_portal_start("127.0.0.1", token, &ops) != ESP_OK) return 4;
            puts("RESTARTED");
        } else break;
        fflush(stdout);
    }
    if (provision_portal_stop() != ESP_OK || provision_portal_stop() != ESP_OK) return 5;
    memset(&saved, 0, sizeof saved);
    return 0;
}
