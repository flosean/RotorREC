#pragma once

#include <stdint.h>

#include "camera_types.h"
#if !defined(RR_CONTROLLER_HOST_TEST) && !defined(RR_RSDK_HOST_TEST)
#include "esp_err.h"
#endif

typedef enum {
    DJI_RSDK_CONNECT_FAILED,
    DJI_RSDK_CONNECT_READY,
    DJI_RSDK_CONNECT_SUBSCRIBE_FAILED,
    DJI_RSDK_CONNECT_REJECTED,
} dji_rs_sdk_connect_result_t;

esp_err_t dji_rs_sdk_init(void);
void dji_rs_sdk_reset(void);
dji_rs_sdk_connect_result_t dji_rs_sdk_connect(uint16_t pairing_code, bool remembered);
bool dji_rs_sdk_resubscribe(void);
int dji_rs_sdk_set_recording(bool recording);
void dji_rs_sdk_get_snapshot(camera_snapshot_t *snapshot);
