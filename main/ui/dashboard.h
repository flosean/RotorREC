#pragma once

#include "camera_types.h"

void dashboard_init(void);
void dashboard_refresh(const camera_controller_state_t *state, bool maintenance);
void dashboard_wifi(const char *ssid, const char *password);
