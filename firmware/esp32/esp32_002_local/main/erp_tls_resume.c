#include "erp_tls_resume.h"
#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"

/* Accessors compiled inside the pinned IDF native transport, never called
 * with an HTTP/custom transport handle. The session is application-owned. */
void huangpu_tls_offer(esp_transport_handle_t native, esp_tls_client_session_t *session);
esp_tls_t *huangpu_tls_live(esp_transport_handle_t native);

static struct {
    esp_tls_client_session_t *session;
    char hostname[128];
    int port;
    uint32_t generation, link;
    int64_t born_us, last_us;
    time_t last_wall;
    mbedtls_x509_time valid_from, valid_to;
} cache;

/* Bound reuse from the original verified handshake, including across reconnects. */
static const int64_t max_age_us = 60LL * 60 * 1000000;

void erp_tls_resume_forget(void)
{
    esp_tls_free_client_session(cache.session);
    memset(&cache, 0, sizeof cache);
}

bool erp_tls_resume_check(const char *hostname, int port, uint32_t generation, uint32_t link)
{
    if (!cache.session) return false;
    int64_t now = esp_timer_get_time();
    time_t wall = time(NULL);
    if (!hostname || strcmp(cache.hostname, hostname) || !generation || generation != cache.generation ||
        !link || link != cache.link || port != cache.port || wall < cache.last_wall || now < cache.last_us ||
        now - cache.born_us >= max_age_us || mbedtls_x509_time_is_future(&cache.valid_from) ||
        mbedtls_x509_time_is_past(&cache.valid_to)) {
        erp_tls_resume_forget();
        return false;
    }
    cache.last_us = now;
    cache.last_wall = wall;
    return true;
}

bool erp_tls_resume_offer(esp_transport_handle_t native)
{
    if (!cache.session) return false;
    huangpu_tls_offer(native, cache.session);
    return true;
}

void erp_tls_resume_detach(esp_transport_handle_t native)
{
    huangpu_tls_offer(native, NULL);
}

void erp_tls_resume_record(esp_transport_handle_t native, bool offered, const char *hostname,
                           int port, uint32_t generation, uint32_t link)
{
    esp_tls_t *tls = huangpu_tls_live(native);
    if (!tls || !hostname || strlen(hostname) >= sizeof cache.hostname || !generation || !link) return;
    mbedtls_ssl_context *ssl = esp_tls_get_ssl_context(tls);
    if (!ssl || mbedtls_ssl_get_version_number(ssl) != MBEDTLS_SSL_VERSION_TLS1_2 ||
        mbedtls_ssl_get_verify_result(ssl) != 0) {
        erp_tls_resume_forget();
        return;
    }
    esp_tls_client_session_t *next = esp_tls_get_client_session(tls);
    if (!next) {
        erp_tls_resume_forget();
        return;
    }
    size_t n = mbedtls_ssl_session_get_id_len(&next->saved_session);
    if (n < 16 || n > 32) {
        esp_tls_free_client_session(next);
        erp_tls_resume_forget();
        return;
    }
    if (offered && cache.session && mbedtls_ssl_session_get_id_len(&cache.session->saved_session) == n &&
        mbedtls_ssl_session_get_ciphersuite_id(&cache.session->saved_session) ==
        mbedtls_ssl_session_get_ciphersuite_id(&next->saved_session) &&
        !memcmp(mbedtls_ssl_session_get_id(&cache.session->saved_session),
                mbedtls_ssl_session_get_id(&next->saved_session), n)) {
        /* Server echoed the offered session ID/cipher and Finished verified.
         * Keep the original age limit even after successful abbreviated handshakes. */
        esp_tls_free_client_session(next);
        ESP_LOGI("erp_tls", "TLS1.2 session ID restored");
        return;
    }

    if (offered) ESP_LOGI("erp_tls", "TLS1.2 full handshake after offer");
    erp_tls_resume_forget();
    const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(ssl);
    if (!peer) {
        esp_tls_free_client_session(next);
        return;
    }
    cache.valid_from = peer->valid_from;
    cache.valid_to = peer->valid_to;
    for (const mbedtls_x509_crt *c = peer->next; c; c = c->next) {
        if (mbedtls_x509_time_cmp(&c->valid_from, &cache.valid_from) > 0) cache.valid_from = c->valid_from;
        if (mbedtls_x509_time_cmp(&c->valid_to, &cache.valid_to) < 0) cache.valid_to = c->valid_to;
    }
    cache.session = next;
    strcpy(cache.hostname, hostname);
    cache.port = port;
    cache.generation = generation;
    cache.link = link;
    cache.born_us = cache.last_us = esp_timer_get_time();
    cache.last_wall = time(NULL);
    erp_tls_resume_check(hostname, port, generation, link);
}
