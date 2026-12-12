#pragma once

#include "camera_types.h"
#if !defined(RR_CONTROLLER_HOST_TEST) && !defined(RR_NANO_HOST_TEST)
#include "esp_err.h"
#endif

esp_err_t dji_nano_init(void);
void dji_nano_start(void);
void dji_nano_request_pairing(void);
esp_err_t dji_nano_request_recording(bool start);
void dji_nano_get_state(camera_controller_state_t *state);
