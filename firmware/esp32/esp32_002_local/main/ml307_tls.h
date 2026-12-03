#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
typedef struct ml307_tls_stream ml307_tls_stream_t;
esp_err_t ml307_tls_open(const char *url, const char *authorization, const char *json_or_NULL,
                         ml307_tls_stream_t **out, int *status);
int ml307_tls_read(ml307_tls_stream_t *, void *, size_t);
bool ml307_tls_valid(ml307_tls_stream_t *);
void ml307_tls_close(ml307_tls_stream_t *);
esp_err_t ml307_tls_post(const char *,const char *,const char *,char *,size_t,int *);
