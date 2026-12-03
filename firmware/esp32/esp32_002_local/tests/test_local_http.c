#include "local_http_policy.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_coordinates(void)
{
    for (uint8_t row = 1; row <= 10; ++row) {
        for (uint8_t column = 1; column <= 4; ++column) {
            char body[40];
            snprintf(body, sizeof(body), "{\"row\":%u,\"column\":%u}", row, column);
            uint8_t decoded_row, decoded_column;
            assert(local_http_coordinates(body, strlen(body), &decoded_row, &decoded_column));
            assert(row == decoded_row && column == decoded_column);
        }
    }

    const char reversed[] = " \n{\t\"column\" : 3,\r\n \"row\": 8 } ";
    uint8_t row = 0, column = 0;
    assert(local_http_coordinates(reversed, sizeof(reversed) - 1, &row, &column));
    assert(row == 8 && column == 3);

    const char *const invalid[] = {
        "", "{}", "[]", "{\"row\":1}", "{\"row\":0,\"column\":1}",
        "{\"row\":11,\"column\":0}", "{\"row\":256,\"column\":1}",
        "{\"row\":-1,\"column\":1}", "{\"row\":01,\"column\":1}",
        "{\"row\":1,\"column\":5}", "{\"row\":1,\"column\":0}",
        "{\"row\":1,\"column\":1e0}", "{\"row\":1.0,\"column\":1}",
        "{\"row\":true,\"column\":1}", "{\"row\":\"1\",\"column\":1}",
        "{\"Row\":1,\"column\":1}", "{\"row\":1,\"row\":2}",
        "{\"row\":1,\"column\":2,\"row\":1}", "{\"row\":1,\"column\":1,\"mask\":17}",
        "{\"row\":1,\"column\":1,\"hold_ms\":200}", "{\"row\":1,\"column\":1}{}",
        "{\"row\":1,\"column\":1,}", "{\"row\":1,\"column\":1}x",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        assert(!local_http_coordinates(invalid[i], strlen(invalid[i]), &row, &column));
    }
    const char embedded_null[] = "{\"row\":1,\"column\":1}\0";
    assert(!local_http_coordinates(embedded_null, sizeof(embedded_null) - 1, &row, &column));

    char oversized[LOCAL_OPEN_BODY_MAX + 1];
    memset(oversized, ' ', sizeof(oversized));
    memcpy(oversized, "{\"row\":1,\"column\":1}", sizeof("{\"row\":1,\"column\":1}") - 1);
    assert(local_http_coordinates(oversized, LOCAL_OPEN_BODY_MAX, &row, &column));
    assert(!local_http_coordinates(oversized, sizeof(oversized), &row, &column));
}

static void test_bearer_and_origin(void)
{
    const char token[] = "abcdefghijklmnopqrstuvwxyz0123456789_-";
    const char good[] = "Bearer abcdefghijklmnopqrstuvwxyz0123456789_-";
    assert(local_http_token_valid(token));
    assert(!local_http_token_valid("too-short"));
    assert(!local_http_token_valid("abcdefghijklmnopqrstuvwxyz0123456789 /"));
    assert(local_http_bearer_matches(token, good));
    assert(local_http_bearer_matches(token, "bearer abcdefghijklmnopqrstuvwxyz0123456789_-"));
    assert(!local_http_bearer_matches(token, NULL));
    assert(!local_http_bearer_matches(token, token));
    assert(!local_http_bearer_matches(token, "Basic abcdefghijklmnopqrstuvwxyz0123456789_-"));
    assert(!local_http_bearer_matches(token, "Bearer abcdefghijklmnopqrstuvwxyz0123456789_0"));
    assert(!local_http_bearer_matches(token, "Bearer abcdefghijklmnopqrstuvwxyz0123456789_- "));

    const char ip[] = "192.168.1.30";
    assert(local_http_same_origin(ip, ip, NULL));
    assert(local_http_same_origin(ip, ip, "http://192.168.1.30:80"));
    assert(local_http_same_origin(ip, "192.168.1.30:80", "http://192.168.1.30"));
    assert(!local_http_same_origin(ip, ip, ""));
    assert(!local_http_same_origin(ip, "evil.test", NULL));
    assert(!local_http_same_origin(ip, ip, "http://evil.test"));
    assert(!local_http_same_origin(ip, ip, "http://192.168.1.30.evil.test"));
    assert(!local_http_same_origin(ip, ip, "http://192.168.1.30:81"));
    assert(!local_http_same_origin(ip, ip, "https://192.168.1.30"));
    assert(!local_http_same_origin(ip, NULL, NULL));
}

static void test_lease(void)
{
    local_http_lease_t lease = {0};
    assert(!local_http_lease_authorize(&lease, 0, 0, true));
    assert(local_http_lease_authorize(&lease, 1, 0, false));
    assert(local_http_lease_authorize(&lease, 1, LOCAL_LEASE_US - 1, false));
    assert(!local_http_lease_authorize(&lease, 1, LOCAL_LEASE_US, false));
    assert(!local_http_lease_authorize(&lease, 2, LOCAL_LEASE_US + 1, false));
    assert(local_http_lease_authorize(&lease, 2, LOCAL_LEASE_US + 1, true));
    assert(!local_http_lease_active(&lease, 1, LOCAL_LEASE_US + 2));
    assert(local_http_lease_active(&lease, 2, LOCAL_LEASE_US + 2));
}

int main(void)
{
    test_coordinates();
    test_bearer_and_origin();
    test_lease();
    puts("PASS HTTP policy (coordinates, authentication, same origin, session epochs)");
}
