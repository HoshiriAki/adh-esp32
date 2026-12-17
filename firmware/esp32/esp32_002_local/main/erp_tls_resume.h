#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_transport.h"

/* Under erp_post_in_use, for the one authenticated wired ERP origin only. */
bool erp_tls_resume_check(const char *hostname, int port, uint32_t generation, uint32_t link);
bool erp_tls_resume_offer(esp_transport_handle_t native);
void erp_tls_resume_detach(esp_transport_handle_t native);
void erp_tls_resume_record(esp_transport_handle_t native, bool offered, const char *hostname,
                           int port, uint32_t generation, uint32_t link);
void erp_tls_resume_forget(void);
