#pragma once

#include <stdbool.h>
#include <stdint.h>
#ifndef PROVISION_BUTTON_HOST_TEST
#include "esp_err.h"
#endif

#define PROVISION_BUTTON_DEBOUNCE_MS 30u
#define PROVISION_BUTTON_RELEASE_MS 100u
#define PROVISION_BUTTON_HOLD_MS 5000u

/* Pure, active-low FSM. now_ms must be monotonic, nondecreasing milliseconds
 * (production: nonnegative esp_timer_get_time() / 1000); no rollback or wrap. */
typedef struct {
    uint64_t raw_since_ms, press_since_ms;
    bool initialized, raw_pressed, stable_pressed, armed, fired;
} provision_button_fsm_t;

void provision_button_fsm_init(provision_button_fsm_t *fsm);
bool provision_button_fsm_sample(provision_button_fsm_t *fsm,
                                 bool pressed, uint64_t now_ms);

#ifndef PROVISION_BUTTON_HOST_TEST
/* Application startup only, never a reset/strap hook. callback runs in the
 * sampler task and must only notify the controller (nonblocking).
 * CONFIG_CAB_SETUP_BUTTON_YN038 selects the documented YN038 SW2/GPIO0
 * mapping; absent/disabled => ESP_ERR_NOT_SUPPORTED, with no GPIO access.
 * Single start; NULL callback => INVALID_ARG, repeat => INVALID_STATE. */
esp_err_t provision_button_start(void (*callback)(void *), void *context);
#endif
