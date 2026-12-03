#include "local_http_policy.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

bool local_http_token_valid(const char *token)
{
    if (token == NULL) {
        return false;
    }

    size_t length = strlen(token);
    if (length < LOCAL_TOKEN_MIN || length > LOCAL_TOKEN_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        char c = token[i];
        bool safe = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                    (c >= 'a' && c <= 'z') || strchr("-._~", c) != NULL;
        if (!safe) {
            return false;
        }
    }
    return true;
}

bool local_http_bearer_matches(const char *token, const char *authorization)
{
    const char prefix[] = "Bearer ";
    if (authorization == NULL || strncasecmp(authorization, prefix, sizeof(prefix) - 1) != 0) {
        return false;
    }

    const char *candidate = authorization + sizeof(prefix) - 1;
    size_t length = strlen(token);
    if (strlen(candidate) != length) {
        return false;
    }
    unsigned char mismatch = 0;
    for (size_t i = 0; i < length; ++i) {
        mismatch |= (unsigned char)token[i] ^ (unsigned char)candidate[i];
    }
    return mismatch == 0;
}

bool local_http_same_origin(const char *ip, const char *host, const char *origin)
{
    char host_with_port[sizeof("255.255.255.255:80")];
    char origin_base[sizeof("http://255.255.255.255")];
    char origin_with_port[sizeof("http://255.255.255.255:80")];

    if (ip == NULL || ip[0] == '\0' || strlen(ip) >= sizeof("255.255.255.255") ||
        host == NULL) {
        return false;
    }
    snprintf(host_with_port, sizeof(host_with_port), "%s:80", ip);
    if (strcmp(host, ip) != 0 && strcmp(host, host_with_port) != 0) {
        return false;
    }
    if (origin == NULL) {
        return true;
    }
    snprintf(origin_base, sizeof(origin_base), "http://%s", ip);
    snprintf(origin_with_port, sizeof(origin_with_port), "http://%s:80", ip);
    return strcmp(origin, origin_base) == 0 || strcmp(origin, origin_with_port) == 0;
}

typedef struct {
    const char *next;
    const char *end;
} json_reader_t;

static void skip_space(json_reader_t *reader)
{
    while (reader->next < reader->end &&
           memchr(" \t\r\n", *reader->next, 4) != NULL) {
        ++reader->next;
    }
}

static bool consume(json_reader_t *reader, const char *literal)
{
    skip_space(reader);
    size_t size = strlen(literal);
    if ((size_t)(reader->end - reader->next) < size ||
        memcmp(reader->next, literal, size) != 0) {
        return false;
    }
    reader->next += size;
    return true;
}

static bool read_coordinate(json_reader_t *reader, uint8_t *value, uint8_t upper_bound)
{
    if (*value != 0 || !consume(reader, ":")) {
        return false;
    }
    skip_space(reader);
    if (reader->next == reader->end || *reader->next < '1' || *reader->next > '9') {
        return false;
    }

    unsigned int parsed = 0;
    while (reader->next < reader->end &&
           *reader->next >= '0' && *reader->next <= '9') {
        parsed = 10 * parsed + (unsigned int)(*reader->next++ - '0');
        if (parsed > upper_bound) {
            return false;
        }
    }
    *value = (uint8_t)parsed;
    return true;
}

bool local_http_coordinates(const char *body, size_t size, uint8_t *row, uint8_t *column)
{
    if (body == NULL || size == 0 || size > LOCAL_OPEN_BODY_MAX) {
        return false;
    }
    json_reader_t reader = {body, body + size};
    uint8_t parsed_row = 0;
    uint8_t parsed_column = 0;

    if (!consume(&reader, "{")) {
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        bool valid;
        if (consume(&reader, "\"row\"")) {
            valid = read_coordinate(&reader, &parsed_row, 10);
        } else if (consume(&reader, "\"column\"")) {
            valid = read_coordinate(&reader, &parsed_column, 4);
        } else {
            return false;
        }
        if (!valid || !consume(&reader, i == 0 ? "," : "}")) {
            return false;
        }
    }
    skip_space(&reader);
    if (reader.next != reader.end || parsed_row == 0 || parsed_column == 0) {
        return false;
    }

    *row = parsed_row;
    *column = parsed_column;
    return true;
}

bool local_http_lease_active(const local_http_lease_t *lease, uint32_t network, int64_t now_us)
{
    return network != 0 && lease->network == network && now_us < lease->expires_us;
}

bool local_http_lease_authorize(local_http_lease_t *lease, uint32_t network, int64_t now_us,
                                bool renew)
{
    if (network == 0) {
        return false;
    }
    if (renew || lease->network == 0) {
        *lease = (local_http_lease_t){
            .network = network,
            .expires_us = now_us + LOCAL_LEASE_US,
        };
    }
    return local_http_lease_active(lease, network, now_us);
}
