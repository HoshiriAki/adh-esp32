#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct ml307_tls_stream ml307_tls_stream_t;
esp_err_t ml307_tls_open(const char *url, const char *authorization, const char *json_or_NULL,
                         ml307_tls_stream_t **out, int *status);
/* OTA HTTPS GET on an existing network generation; never reacquire a new generation. */
esp_err_t ml307_tls_open_pinned(const char *url, const char *authorization, uint32_t generation,
                                int64_t deadline_us, ml307_tls_stream_t **out, int *status);
int ml307_tls_read(ml307_tls_stream_t *, void *, size_t);
bool ml307_tls_valid(ml307_tls_stream_t *);
void ml307_tls_close(ml307_tls_stream_t *);
esp_err_t ml307_tls_post(const char *,const char *,const char *,char *,size_t,int *);

/* Internal R1 authenticated stream: one exclusive UART lease owned by one
 * task, bound by a physical-PDP fence instead of the application generation.
 * Close using ml307_tls_close(). No HTTPS framing is sent or parsed here. */
esp_err_t ml307_tls_stream_open(const char *hostname, bool (*physical_valid)(void *), void *context,
                                ml307_tls_stream_t **out);
/* Read returns 0 only for healthy bounded idle; failures/EOF are -1. */
int ml307_tls_stream_read(ml307_tls_stream_t *, void *, size_t, int64_t deadline);
int ml307_tls_stream_write(ml307_tls_stream_t *, const void *, size_t, int64_t deadline);
