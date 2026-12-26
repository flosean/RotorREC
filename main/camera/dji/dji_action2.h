#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "../camera_types.h"

#ifndef RR_CONTROLLER_HOST_TEST
#include "esp_err.h"
#include "esp_gap_ble_api.h"
#endif

typedef enum {
    DJI_ACTION2_IDLE,
    DJI_ACTION2_SESSION_SETUP,
    DJI_ACTION2_WAITING_APPROVAL,
    DJI_ACTION2_READY,
    DJI_ACTION2_REJECTED,
} dji_action2_stage_t;

typedef struct {
    dji_action2_stage_t stage;
    bool recording;
    bool recording_valid;
    bool saving;
    bool battery_valid;
    camera_snapshot_t snapshot;
    bool command_pending;
    bool profile_save_error;
    int last_command_result;
    int8_t rssi;
} dji_action2_state_t;

typedef void (*dji_action2_disconnect_callback_t)(void);

void dji_action2_init(dji_action2_disconnect_callback_t disconnect_callback);
void dji_action2_load_profile(void);
bool dji_action2_get_profile(uint8_t address[ESP_BD_ADDR_LEN], uint8_t *address_type);
void dji_action2_reset(void);
void dji_action2_detach(void);
esp_err_t dji_action2_begin_session(void);
esp_err_t dji_action2_begin_selected(void);
bool dji_action2_confirm_selected(void);
esp_err_t dji_action2_trigger_pairing(void);
esp_err_t dji_action2_set_recording(bool recording, bool auto_video);
bool dji_action2_is_ready(void);
void dji_action2_get_state(dji_action2_state_t *state);
