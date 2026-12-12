#pragma once

#include "camera_controller.h"

esp_err_t gopro_init(bool auto_wake);
void gopro_start(void);
esp_err_t gopro_request_recording(bool recording);
esp_err_t gopro_request_hilight(void);
void gopro_request_pairing(void);
void gopro_get_state(camera_controller_state_t *state);
