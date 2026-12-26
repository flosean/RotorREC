#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CAMERA_PROTOCOL_NONE,
    CAMERA_PROTOCOL_DJI_RSDK,
    CAMERA_PROTOCOL_DJI_ACTION2,
    CAMERA_PROTOCOL_GOPRO,
    CAMERA_PROTOCOL_DJI_NANO,
} camera_protocol_t;

typedef enum {
    CAMERA_PHASE_INITIALIZING,
    CAMERA_PHASE_IDLE,
    CAMERA_PHASE_SCANNING,
    CAMERA_PHASE_VERIFYING,
    CAMERA_PHASE_ACTION2_SESSION,
    CAMERA_PHASE_ACTION2_PAIRING,
    CAMERA_PHASE_WAITING_STATUS,
    CAMERA_PHASE_READY,
    CAMERA_PHASE_RECONNECTING,
    CAMERA_PHASE_SCAN_FAILED,
    CAMERA_PHASE_GATT_MISMATCH,
    CAMERA_PHASE_PAIR_REJECTED,
    CAMERA_PHASE_SUBSCRIBE_FAILED,
    CAMERA_PHASE_LINK_PAUSED,
} camera_phase_t;

typedef struct {
    bool valid;
    bool recording_valid; /* Fresh, recognized video mode and recording state. */
    bool record_time_valid;
    bool remain_time_valid;
    bool remain_capacity_valid;
    bool parameters_valid;
    bool mode_valid;
    bool video_mode;
    bool record_time_estimated;
    bool preset_valid;
    bool hilights_valid;
    bool sleeping;
    bool power_on; /* R SDK explicitly reported normal power mode. */
    bool pre_recording;
    bool starting; /* Action 2 02/70 transitional 0x41, before actual REC. */
    bool photo_mode;
    bool total_capacity_valid;
    bool battery_mv_valid;
    bool battery_temp_valid;
    bool battery_ma_valid;
    uint32_t total_capacity; /* MB on the active storage medium. */
    uint16_t battery_mv;
    int16_t battery_temp_c10; /* Battery sensor, independent of thermal warnings. */
    int32_t battery_ma;
    uint32_t preset; /* GoPro preset ID or DJI custom mode (0 = general). */
    uint8_t hilights;
    char eis[5];
    bool storage_valid;
    bool temperature_valid;
    bool cold_valid;
    bool write_speed_valid;
    uint8_t storage; /* 0 OK, 1 full, 2 missing, 3 format error, 4 busy, 8 changed. */
    uint8_t temperature; /* 0 normal, 1 warning, 2 blocked, 3 shutdown imminent. */
    bool cold;
    bool write_speed_error;
    bool recording;
    uint8_t battery;
    uint32_t record_time;
    uint32_t remain_time;
    uint32_t remain_capacity;
    /* Raw Nano 02/80 windows for comparing timer widths with the camera. */
    uint8_t nano_time_bytes[8];
    char mode[21];
    char parameters[21];
} camera_snapshot_t;

enum {
    CAMERA_WARN_SD_MISSING = 1, CAMERA_WARN_SD_FULL = 2, CAMERA_WARN_SD_ERROR = 4,
    CAMERA_WARN_SD_SLOW = 8, CAMERA_WARN_MODE = 16, CAMERA_WARN_HOT = 32,
    CAMERA_WARN_COLD = 64, CAMERA_WARN_LOW_TIME = 128, CAMERA_WARN_LOW_BATTERY = 256,
    CAMERA_WARN_SLEEP = 512, CAMERA_WARN_PRE_RECORD = 1024,
    CAMERA_WARN_INT_FULL = 2048, CAMERA_WARN_STORAGE_FULL = 4096,
    CAMERA_WARN_CHECK_STORAGE = 8192, CAMERA_WARN_SD_BUSY = 16384, CAMERA_WARN_SD_CHANGED = 32768,
    CAMERA_STORAGE_WARNINGS = CAMERA_WARN_SD_MISSING | CAMERA_WARN_SD_FULL | CAMERA_WARN_SD_ERROR |
        CAMERA_WARN_SD_SLOW | CAMERA_WARN_INT_FULL | CAMERA_WARN_STORAGE_FULL |
        CAMERA_WARN_CHECK_STORAGE | CAMERA_WARN_SD_BUSY | CAMERA_WARN_SD_CHANGED,
};
/* Only inspect fresh snapshots. A zero usable capacity does not prove that
 * a removable card is missing. Absence of a capacity field is not zero. */
static inline uint16_t camera_storage_warnings(camera_protocol_t protocol, const camera_snapshot_t *v)
{
    uint16_t flags = 0;
    if (v->storage_valid) {
        switch (v->storage) {
        case 1: flags = protocol == CAMERA_PROTOCOL_DJI_NANO ? CAMERA_WARN_INT_FULL :
                        protocol == CAMERA_PROTOCOL_DJI_ACTION2 ? CAMERA_WARN_STORAGE_FULL :
                        CAMERA_WARN_SD_FULL; break;
        case 2: flags = CAMERA_WARN_SD_MISSING; break;
        case 3: flags = CAMERA_WARN_SD_ERROR; break;
        case 4: flags = CAMERA_WARN_SD_BUSY; break;
        case 8: flags = CAMERA_WARN_SD_CHANGED; break;
        }
    }
    if (!flags && v->remain_capacity_valid && !v->remain_capacity)
        flags = CAMERA_WARN_CHECK_STORAGE;
    if (v->write_speed_valid && v->write_speed_error) flags |= CAMERA_WARN_SD_SLOW;
    return flags;
}

static inline bool camera_start_blocked(camera_protocol_t protocol, const camera_snapshot_t *v)
{
    return camera_storage_warnings(protocol, v) != 0 ||
        (v->temperature_valid && v->temperature >= 2) || v->sleeping || v->pre_recording;
}

static inline const char *camera_warning_message(uint16_t warnings)
{
    if (warnings & CAMERA_WARN_SD_MISSING) return "!NO SD CARD";
    if (warnings & CAMERA_WARN_SD_FULL) return "!SD FULL";
    if (warnings & CAMERA_WARN_STORAGE_FULL) return "!STORAGE FULL";
    if (warnings & CAMERA_WARN_INT_FULL) return "!INT FULL";
    if (warnings & CAMERA_WARN_SD_ERROR) return "!SD ERROR";
    if (warnings & CAMERA_WARN_SD_BUSY) return "!SD BUSY";
    if (warnings & CAMERA_WARN_SD_CHANGED) return "!SD CHANGED";
    if (warnings & CAMERA_WARN_CHECK_STORAGE) return "!CHECK STORAGE";
    if (warnings & CAMERA_WARN_SD_SLOW) return "!SD TOO SLOW";
    if (warnings & CAMERA_WARN_SLEEP) return "!WAKE CAMERA";
    if (warnings & CAMERA_WARN_MODE) return "!SELECT VIDEO";
    if (warnings & CAMERA_WARN_HOT) return "!CAM TOO HOT";
    if (warnings & CAMERA_WARN_PRE_RECORD) return "!PRE-REC ONLY";
    if (warnings & CAMERA_WARN_COLD) return "!CAM TOO COLD";
    if (warnings & CAMERA_WARN_LOW_TIME) return "!LOW REC TIME";
    if (warnings & CAMERA_WARN_LOW_BATTERY) return "!LOW CAM BAT";
    return "";
}

typedef enum {
    CAMERA_RECORD_OK,
    CAMERA_RECORD_STARTING,
    CAMERA_RECORD_STOPPING,
    CAMERA_RECORD_START_FAILED,
    CAMERA_RECORD_STOP_FAILED,
    CAMERA_RECORD_UNKNOWN,
    CAMERA_RECORD_UNEXPECTED_STOP,
} camera_record_result_t;

static inline const char *camera_record_message(camera_record_result_t result)
{
    switch (result) {
    case CAMERA_RECORD_STARTING: return "REC STARTING";
    case CAMERA_RECORD_STOPPING: return "REC STOPPING";
    case CAMERA_RECORD_START_FAILED: return "!REC FAILED";
    case CAMERA_RECORD_STOP_FAILED: return "!NOT STOPPED";
    case CAMERA_RECORD_UNKNOWN: return "!REC UNKNOWN";
    case CAMERA_RECORD_UNEXPECTED_STOP: return "!REC STOPPED";
    default: return "";
    }
}

typedef struct {
    camera_protocol_t protocol;
    camera_phase_t phase;
    uint16_t pairing_code;
    int last_command_result;
    camera_record_result_t record_result;
    uint32_t manual_command_sequence;
    bool manual_record_target;
    bool manual_pairing;
    uint8_t stop_delay_remaining;
    bool stop_review;
    bool stop_persistence_error;
    bool profile_save_error; /* A BLE link alone does not prove the target was saved. */
    uint16_t warnings;
    bool command_pending;
    bool link_connected; /* Also true while pairing/waiting for status. */
    bool recording;
    bool recording_valid;
    bool saving;
    bool battery_valid;
    int8_t rssi;
    camera_snapshot_t snapshot;
} camera_controller_state_t;

static inline bool camera_can_set_recording(const camera_controller_state_t *state, bool start)
{
    if (state->phase != CAMERA_PHASE_READY || !state->recording_valid ||
        state->saving || state->command_pending) return false;
    if (!start || state->recording) return true;
    return !(state->warnings & (CAMERA_WARN_MODE | CAMERA_STORAGE_WARNINGS)) &&
        !(state->snapshot.valid && camera_start_blocked(state->protocol, &state->snapshot));
}

static inline bool camera_can_request_recording(const camera_controller_state_t *state)
{
    return camera_can_set_recording(state, !state->recording);
}

static inline bool camera_stop_review_visible(const camera_controller_state_t *state)
{
    return state->stop_review && state->recording && camera_can_set_recording(state, false) &&
        !state->snapshot.starting && state->record_result == CAMERA_RECORD_OK && !state->stop_persistence_error;
}

static inline const char *camera_alert(const camera_controller_state_t *state)
{
    if (state->record_result == CAMERA_RECORD_START_FAILED && (state->warnings & CAMERA_STORAGE_WARNINGS))
        return camera_warning_message(state->warnings);
    if (state->record_result != CAMERA_RECORD_OK) return camera_record_message(state->record_result);
    if (state->stop_persistence_error) return "!STOP NOT SAVED";
    if (camera_stop_review_visible(state)) return "!REC STILL ON";
    return camera_warning_message(state->warnings);
}
