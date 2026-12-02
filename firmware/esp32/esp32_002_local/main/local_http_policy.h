#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LOCAL_TOKEN_MIN 32
#define LOCAL_TOKEN_MAX 128
#define LOCAL_OPEN_BODY_MAX 96
#define LOCAL_LEASE_US (INT64_C(15) * 60 * 1000000)

typedef struct {
    uint32_t network;
    int64_t expires_us;
} local_http_lease_t;

bool local_http_token_valid(const char *token);
bool local_http_bearer_matches(const char *token, const char *authorization);
bool local_http_same_origin(const char *ip, const char *host, const char *origin);
bool local_http_coordinates(const char *body, size_t size, uint8_t *row, uint8_t *column);
bool local_http_lease_active(const local_http_lease_t *lease, uint32_t network, int64_t now_us);
bool local_http_lease_authorize(local_http_lease_t *lease, uint32_t network, int64_t now_us,
                                bool renew);
