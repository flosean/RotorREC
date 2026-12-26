#include <stdio.h>
#include <string.h>

#ifdef RR_RSDK_HOST_TEST
#include "dji_rs_sdk_test_platform.h"
#else
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "command_logic.h"
#include "connect_logic.h"
#include "data.h"
#include "dji_protocol_data_structures.h"
#include "enums_logic.h"
#endif
#include "dji_rs_sdk.h"

static portMUX_TYPE s_snapshot_mux = portMUX_INITIALIZER_UNLOCKED;
static camera_snapshot_t s_snapshot;
static TickType_t s_snapshot_tick;
static TickType_t s_parameters_tick;
static uint32_t s_status_generation;
static uint8_t s_mode;

static const char *resolution_name(uint8_t resolution)
{
    switch (resolution) {
        case VIDEO_RESOLUTION_1080P: return "1080P";
        case VIDEO_RESOLUTION_4K_16_9: return "4K 16:9";
        case VIDEO_RESOLUTION_2K_16_9: return "2.7K 16:9";
        case VIDEO_RESOLUTION_1080P_9_16: return "1080P 9:16";
        case VIDEO_RESOLUTION_2K_9_16: return "2.7K 9:16";
        case VIDEO_RESOLUTION_2K_4_3: return "2.7K 4:3";
        case VIDEO_RESOLUTION_4K_4_3: return "4K 4:3";
        case VIDEO_RESOLUTION_4K_9_16: return "4K 9:16";
        default: return "--";
    }
}

static const char *fps_name(uint8_t fps)
{
    switch (fps) {
        case FPS_24: return "24";
        case FPS_25: return "25";
        case FPS_30: return "30";
        case FPS_48: return "48";
        case FPS_50: return "50";
        case FPS_60: return "60";
        case FPS_100: return "100";
        case FPS_120: return "120";
        case FPS_200: return "200";
        case FPS_240: return "240";
        default: return "--";
    }
}

static const char *mode_name(uint8_t mode)
{
    switch (mode) {
        case CAMERA_MODE_NORMAL: return "VIDEO";
        case CAMERA_MODE_SLOW_MOTION: return "SLOW MOTION";
        case CAMERA_MODE_TIMELAPSE: return "TIMELAPSE";
        case CAMERA_MODE_PHOTO: return "PHOTO";
        case CAMERA_MODE_HYPERLAPSE: return "HYPERLAPSE";
        case CAMERA_MODE_SUPERNIGHT: return "SUPERNIGHT";
        case CAMERA_MODE_PANORAMIC_VIDEO_360: return "360 VIDEO";
        case CAMERA_MODE_HYPERLAPSE_360: return "360 HYPERLAPSE";
        case CAMERA_MODE_PANORAMIC_PHOTO_360: return "360 PHOTO";
        case CAMERA_MODE_BOOST_VIDEO_360: return "BOOST VIDEO";
        case CAMERA_MODE_PANORAMIC_SUPERNIGHT_360: return "360 SUPERNIGHT";
        case CAMERA_MODE_SINGLE_LENS_SUPERNIGHT_360: return "LENS SUPERNIGHT";
        default: return "CAMERA";
    }
}

static void camera_status_callback(void *data)
{
    const camera_status_push_command_frame *status = data;
    if (status != NULL) {
        const char *resolution = resolution_name(status->video_resolution);
        const char *fps = fps_name(status->fps_idx);
        char parameters[sizeof(s_snapshot.parameters)];
        snprintf(parameters, sizeof(parameters), "%s %s", resolution, fps);
        portENTER_CRITICAL(&s_snapshot_mux);
        bool same_mode = s_snapshot.valid && s_mode == status->camera_mode &&
            (TickType_t)(xTaskGetTickCount() - s_snapshot_tick) < pdMS_TO_TICKS(5000);
        s_mode = status->camera_mode;
        s_snapshot.valid = true;
        s_snapshot_tick = xTaskGetTickCount();
        ++s_status_generation;
        s_snapshot.recording = status->camera_status == CAMERA_STATUS_PHOTO_OR_RECORDING;
        s_snapshot.battery = status->camera_bat_percentage;
        s_snapshot.record_time = status->record_time;
        s_snapshot.remain_time = status->remain_time;
        s_snapshot.remain_capacity = status->remain_capacity;
        /* Photo/burst fields use different units; unknown modes remain unknown. */
        bool video = s_mode == CAMERA_MODE_NORMAL ||
                     s_mode == CAMERA_MODE_SLOW_MOTION ||
                     s_mode == CAMERA_MODE_TIMELAPSE ||
                     s_mode == CAMERA_MODE_HYPERLAPSE ||
                     s_mode == CAMERA_MODE_SUPERNIGHT ||
                     s_mode == CAMERA_MODE_PANORAMIC_VIDEO_360 ||
                     s_mode == CAMERA_MODE_HYPERLAPSE_360 ||
                     s_mode == CAMERA_MODE_BOOST_VIDEO_360 ||
                     s_mode == CAMERA_MODE_PANORAMIC_SUPERNIGHT_360 ||
                     s_mode == CAMERA_MODE_SINGLE_LENS_SUPERNIGHT_360;
        s_snapshot.sleeping = status->power_mode == 3;
        s_snapshot.power_on = status->power_mode == 0;
        s_snapshot.pre_recording = video && status->camera_status == CAMERA_STATUS_PRE_RECORDING;
        s_snapshot.preset_valid = status->user_mode <= 5;
        s_snapshot.preset = status->user_mode;
        static const char *const eis[] = {"OFF", "RS", "HS", "RS+", "HB"};
        strcpy(s_snapshot.eis, video && status->eis_mode < sizeof(eis) / sizeof(eis[0])
            ? eis[status->eis_mode] : "");
        /* PRE_RECORDING is a buffer, not confirmation that a file is recording.
         * Photo, playback, streaming and unknown states cannot authorize shutter. */
        s_snapshot.recording_valid = video && status->power_mode == 0 &&
            (status->camera_status == CAMERA_STATUS_SCREEN_OFF ||
             status->camera_status == CAMERA_STATUS_LIVE_STREAMING ||
             status->camera_status == CAMERA_STATUS_PHOTO_OR_RECORDING);
        s_snapshot.record_time_valid = s_snapshot.recording_valid;
        s_snapshot.remain_time_valid = video && status->remain_time != UINT32_MAX;
        s_snapshot.remain_capacity_valid = status->remain_capacity != UINT32_MAX;
        s_snapshot.mode_valid = strcmp(mode_name(s_mode), "CAMERA") != 0;
        s_snapshot.video_mode = video;
        s_snapshot.temperature_valid = status->temp_over <= 3;
        s_snapshot.temperature = status->temp_over;
        /* 1D06 follows a mode change. Periodic 1D02 must not erase it or
         * extend its lifetime. Never decode legacy resolution IDs for 360. */
        if (!same_mode || s_mode <= CAMERA_MODE_SUBJECT_TRACKING ||
            (TickType_t)(s_snapshot_tick - s_parameters_tick) >= pdMS_TO_TICKS(5000)) {
            s_snapshot.parameters_valid = (s_mode == CAMERA_MODE_NORMAL || s_mode == CAMERA_MODE_SUPERNIGHT) &&
                strcmp(resolution, "--") != 0 && strcmp(fps, "--") != 0;
            s_parameters_tick = s_snapshot_tick;
            strcpy(s_snapshot.mode, mode_name(s_mode));
            strcpy(s_snapshot.parameters, parameters);
        }
        portEXIT_CRITICAL(&s_snapshot_mux);
    }
}

static bool valid_text(const uint8_t *text, uint8_t length)
{
    if (!length || length > 20) return false;
    for (unsigned i = 0; i < length; i++)
        if (text[i] < 32 || text[i] > 126) return false;
    return true;
}

static void new_camera_status_callback(void *data)
{
    const new_camera_status_push_command_frame *status = data;
    if (status != NULL) {
        bool valid = status->type_mode_name == 1 && status->type_mode_param == 2 &&
            valid_text(status->mode_name, status->mode_name_length) &&
            valid_text(status->mode_param, status->mode_param_length);
        portENTER_CRITICAL(&s_snapshot_mux);
        if (s_snapshot.valid && s_mode > CAMERA_MODE_SUBJECT_TRACKING && s_snapshot.mode_valid) {
            s_snapshot.parameters_valid = valid;
            if (valid) {
                memcpy(s_snapshot.mode, status->mode_name, status->mode_name_length);
                s_snapshot.mode[status->mode_name_length] = '\0';
                memcpy(s_snapshot.parameters, status->mode_param, status->mode_param_length);
                s_snapshot.parameters[status->mode_param_length] = '\0';
                s_parameters_tick = xTaskGetTickCount();
            } else {
                strcpy(s_snapshot.mode, mode_name(s_mode));
            }
        }
        portEXIT_CRITICAL(&s_snapshot_mux);
    }
}

esp_err_t dji_rs_sdk_init(void)
{
    esp_err_t result = data_init();
    if (result != ESP_OK) return result;
    data_register_status_update_callback(camera_status_callback);
    data_register_new_status_update_callback(new_camera_status_callback);
    return ESP_OK;
}

void dji_rs_sdk_reset(void)
{
    portENTER_CRITICAL(&s_snapshot_mux);
    memset(&s_snapshot, 0, sizeof(s_snapshot));
    portEXIT_CRITICAL(&s_snapshot_mux);
}

dji_rs_sdk_connect_result_t dji_rs_sdk_connect(uint16_t pairing_code, bool remembered)
{
    uint8_t bluetooth_mac[6];
    if (esp_read_mac(bluetooth_mac, ESP_MAC_BT) != ESP_OK) return DJI_RSDK_CONNECT_FAILED;
    int connected = connect_logic_protocol_connect(0x12345678, sizeof(bluetooth_mac), (const int8_t *)bluetooth_mac,
                                                   0, remembered ? 0 : 1, pairing_code, 0);
    if (connected != 0) {
        return connected == CONNECT_PROTOCOL_REJECTED ? DJI_RSDK_CONNECT_REJECTED : DJI_RSDK_CONNECT_FAILED;
    }

    if (!command_logic_check_version()) return DJI_RSDK_CONNECT_FAILED;
    if (!dji_rs_sdk_resubscribe()) {
        return DJI_RSDK_CONNECT_SUBSCRIBE_FAILED;
    }
    return DJI_RSDK_CONNECT_READY;
}

bool dji_rs_sdk_resubscribe(void)
{
    return connect_logic_get_state() == PROTOCOL_CONNECTED &&
           subscript_camera_status(PUSH_MODE_PERIODIC_WITH_STATE_CHANGE, PUSH_FREQ_2HZ) == 0;
}

int dji_rs_sdk_set_recording(bool recording)
{
    camera_snapshot_t snapshot;
    dji_rs_sdk_get_snapshot(&snapshot);
    if (!snapshot.recording_valid) {
        return -1;
    }
    if (snapshot.recording == recording) return 0;
    if (recording && camera_start_blocked(CAMERA_PROTOCOL_DJI_RSDK, &snapshot)) return -1;
    portENTER_CRITICAL(&s_snapshot_mux);
    s_snapshot.recording_valid = false;
    portEXIT_CRITICAL(&s_snapshot_mux);
    int result = command_logic_set_recording(recording);
    portENTER_CRITICAL(&s_snapshot_mux);
    uint32_t generation = s_status_generation;
    s_snapshot.recording_valid = false;
    portEXIT_CRITICAL(&s_snapshot_mux);
    if (result != 0) return result;
    /* Keep the controller command pending through actual-state confirmation.
     * Do not resend a shutter whose outcome is unknown. */
    TickType_t started = xTaskGetTickCount();
    while ((TickType_t)(xTaskGetTickCount() - started) < pdMS_TO_TICKS(5000)) {
        if (connect_logic_get_state() != PROTOCOL_CONNECTED) break;
        vTaskDelay(pdMS_TO_TICKS(50));
        dji_rs_sdk_get_snapshot(&snapshot);
        portENTER_CRITICAL(&s_snapshot_mux);
        bool updated = s_status_generation != generation;
        portEXIT_CRITICAL(&s_snapshot_mux);
        if (updated && snapshot.recording_valid && snapshot.recording == recording) return 0;
    }
    portENTER_CRITICAL(&s_snapshot_mux);
    s_snapshot.recording_valid = false;
    portEXIT_CRITICAL(&s_snapshot_mux);
    return -3;
}

void dji_rs_sdk_get_snapshot(camera_snapshot_t *snapshot)
{
    if (snapshot == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_snapshot_mux);
    *snapshot = s_snapshot;
    snapshot->valid = snapshot->valid &&
        (TickType_t)(xTaskGetTickCount() - s_snapshot_tick) < pdMS_TO_TICKS(5000);
    snapshot->parameters_valid = snapshot->parameters_valid &&
        (TickType_t)(xTaskGetTickCount() - s_parameters_tick) < pdMS_TO_TICKS(5000);
    if (!snapshot->parameters_valid) strcpy(snapshot->mode, mode_name(s_mode));
    portEXIT_CRITICAL(&s_snapshot_mux);
    if (connect_logic_get_state() != PROTOCOL_CONNECTED) snapshot->valid = false;
    if (!snapshot->valid) {
        snapshot->recording_valid = snapshot->mode_valid = snapshot->preset_valid = false;
        snapshot->eis[0] = 0;
        snapshot->power_on = snapshot->sleeping = snapshot->pre_recording = false;
        snapshot->record_time_valid = snapshot->remain_time_valid = false;
        snapshot->remain_capacity_valid = snapshot->parameters_valid = false;
    }
}
