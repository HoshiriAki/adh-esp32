#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
/* Version 1, no automatic fallback to legacy ERP. Single network-task owner. */
esp_err_t server_session_init(void);
esp_err_t server_session_tick(bool adh_online, bool adh_qualified, bool adh_busy);
bool server_session_ready(void);
uint32_t server_session_generation(void);
bool server_session_command_allowed(uint32_t generation);
const char *server_session_id(void);
bool server_session_legacy_mode(void);
void server_session_legacy_response(uint32_t generation);
/* Authenticated shared device endpoints; same origin and ERP credentials. */
esp_err_t server_session_post(const char *operation, const char *json, char *response, unsigned capacity);
