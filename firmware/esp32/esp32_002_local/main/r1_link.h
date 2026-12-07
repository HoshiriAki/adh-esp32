#pragma once
#include "r1_wire.h"
#include "r1_wss.h"

typedef struct r1_link r1_link_t;
typedef struct {
    char device[65], boot[33], model[33], hardware[33], site[33];
    const char *origin;
    const char *access_key;
} r1_credentials_t;

int64_t r1_link_utc_ms(void);
bool r1_link_random_id(char out[33]);
/* Candidate authenticates and synchronizes, but cannot receive actuation permission until READY. */
esp_err_t r1_link_open(network_transport_t, uint32_t generation, const r1_credentials_t *,
                       const char *pending_id, r1_link_t **out);
esp_err_t r1_link_activate(r1_link_t *);
int r1_link_receive(r1_link_t *, r1_wire_t *out); /* -1 disconnect, 0 idle, +1 message */
esp_err_t r1_link_send(r1_link_t *, const char *type, const char *correlation,
                       const cJSON *payload, char sent_id[33]);
uint32_t r1_link_generation(const r1_link_t *);
void r1_link_close(r1_link_t **);
