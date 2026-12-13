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
int ml307_socket_close(ml307_socket_t *);
/* Used only by the same UART lease holder for registration probes. */
int ml307_socket_command(ml307_socket_t *, const char *command);
/* Unauthenticated network UTC bootstrap, actual TCP_IP §3.15. */
int ml307_socket_sync_clock(ml307_socket_t *);
int ml307_socket_functionality(ml307_socket_t *);
/* ML307R resets its UART session after reporting REBOOTING. */
int ml307_socket_reboot(ml307_socket_t *);

typedef struct {
    int cfun, selection, rat, cause_code, rsrq, rsrp;
    char carrier[16], cause[24];
} ml307_diag_t;
/* Idle UART owner only. All commands are fixed read-only queries. No raw
 * operator name, modem identity or free-text error escapes this interface. */
void ml307_socket_diagnose(ml307_socket_t *s, ml307_diag_t *out);

/* Fixed operator-recovery commands. 0 = terminal OK, 1 = explicit error,
 * -1 = unknown. Numeric CME is retained only if actually present. */
int ml307_socket_enable_reg_urc(ml307_socket_t *, int *cme);
int ml307_socket_select_auto(ml307_socket_t *, int *cme);
void ml307_socket_read_reject(ml307_socket_t *, ml307_diag_t *);
