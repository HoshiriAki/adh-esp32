#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* Portable AT stream core. IO is exclusively leased for the whole TLS session.
 * read returns 0 on its bounded timeout, -1 on error. now uses milliseconds. */
typedef struct {
    void *ctx;
    int (*write)(void *, const void *, size_t);
    int (*read)(void *, void *, size_t, unsigned);
    int64_t (*now)(void *);
    bool (*valid)(void *);
    void (*line)(void *, const char *);
} ml307_socket_io_t;
typedef struct {
    ml307_socket_io_t io;
    bool broken, connected, peer_closed;
    unsigned unread;
    char line[1200];
    size_t used;
} ml307_socket_t;
void ml307_socket_init(ml307_socket_t *, const ml307_socket_io_t *);
/* One attempt only. Reopen starts with confirmed MIPCLOSE barrier. */
int ml307_socket_open(ml307_socket_t *, const char *hostname, unsigned port);
int ml307_socket_write(ml307_socket_t *, const void *, size_t);
int ml307_socket_read(ml307_socket_t *, void *, size_t);
/* One documented cached read transaction; confirmed empty is 0, never EOF.
 * Malformed/incomplete/ambiguous transactions poison the socket. Deadlines are
 * absolute in io.now() milliseconds. The original HTTPS APIs are unchanged. */
int ml307_socket_poll(ml307_socket_t *, void *, size_t, int64_t deadline_ms);
int ml307_socket_close(ml307_socket_t *);
int ml307_socket_close_until(ml307_socket_t *, int64_t deadline_ms);
/* Used only by the same UART lease holder for registration probes. */
int ml307_socket_command(ml307_socket_t *, const char *command);
/* Unauthenticated network UTC bootstrap, actual TCP_IP §3.15. */
int ml307_socket_sync_clock(ml307_socket_t *);
