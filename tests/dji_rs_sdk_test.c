#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define RR_RSDK_HOST_TEST
#include "../main/camera/dji/dji_rs_sdk.c"

static TickType_t clock_ms;
static connect_state_t link = PROTOCOL_CONNECTED;
static int init_result, connect_result, subscribe_result;
static unsigned record_commands;
static int record_result;
static bool confirm_record, target_record, drop_link;
static int version_result;
static int verify_mode;
static camera_status_push_command_frame next_report;
/* This is the actual adapter; only IDF time/locks and the SDK transport are simulated. */
TickType_t xTaskGetTickCount(void) { return clock_ms; }
void vTaskDelay(TickType_t ticks) {
    clock_ms += ticks;
    if (drop_link) link = 0;
    if (confirm_record) {
        next_report.camera_status = target_record ? CAMERA_STATUS_PHOTO_OR_RECORDING : CAMERA_STATUS_LIVE_STREAMING;
        camera_status_callback(&next_report);
    }
}
int esp_read_mac(uint8_t *mac, int kind) { (void)kind; memset(mac, 0, 6); return 0; }
esp_err_t data_init(void) { return init_result; }
void data_register_status_update_callback(void (*callback)(void *)) { assert(!init_result && callback == camera_status_callback); }
void data_register_new_status_update_callback(void (*callback)(void *)) { assert(!init_result && callback == new_camera_status_callback); }
int connect_logic_protocol_connect(uint32_t id, uint8_t size, const int8_t *mac,
                                   uint32_t a, uint8_t b, uint16_t code, uint8_t c) {
    (void)id; (void)size; (void)mac; (void)a; verify_mode = b; (void)code; (void)c; return connect_result;
}
int subscript_camera_status(uint8_t mode, uint8_t frequency) {
    assert(mode == PUSH_MODE_PERIODIC_WITH_STATE_CHANGE && frequency == PUSH_FREQ_2HZ);
    return subscribe_result;
}
connect_state_t connect_logic_get_state(void) { return link; }
bool command_logic_check_version(void) { return version_result == 0; }
int command_logic_set_recording(bool recording) {
    ++record_commands;
    target_record = recording;
    return record_result < 0 ? -2 : record_result;
}

int main(void)
{
    init_result = -1;
    assert(dji_rs_sdk_init() == init_result);
    init_result = 0;
    assert(dji_rs_sdk_init() == ESP_OK);
    assert(dji_rs_sdk_connect(1234, false) == DJI_RSDK_CONNECT_READY && verify_mode == 1);
    assert(dji_rs_sdk_connect(1234, true) == DJI_RSDK_CONNECT_READY && verify_mode == 0);
    version_result = 1;
    assert(dji_rs_sdk_connect(1234, true) == DJI_RSDK_CONNECT_FAILED);
    version_result = -1;
    assert(dji_rs_sdk_connect(1234, true) == DJI_RSDK_CONNECT_FAILED);
    version_result = 0;
    connect_result = CONNECT_PROTOCOL_REJECTED;
    assert(dji_rs_sdk_connect(1234, true) == DJI_RSDK_CONNECT_REJECTED);
    connect_result = -1;
    assert(dji_rs_sdk_connect(1234, true) == DJI_RSDK_CONNECT_FAILED);
    connect_result = 0; subscribe_result = -1;
    assert(dji_rs_sdk_connect(1234, true) == DJI_RSDK_CONNECT_SUBSCRIBE_FAILED);
    assert(!dji_rs_sdk_resubscribe());
    subscribe_result = 0;
    link = 0; assert(!dji_rs_sdk_resubscribe());
    link = PROTOCOL_CONNECTED; assert(dji_rs_sdk_resubscribe() && !record_commands);
    camera_status_push_command_frame report = {.camera_mode = CAMERA_MODE_NORMAL,
        .camera_status = CAMERA_STATUS_PHOTO_OR_RECORDING, .camera_bat_percentage = 85,
        .video_resolution = VIDEO_RESOLUTION_4K_16_9, .fps_idx = FPS_60,
        .record_time = 12, .remain_time = 90, .remain_capacity = 128000};
    camera_snapshot_t snapshot;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.valid && snapshot.power_on && snapshot.recording && snapshot.record_time_valid && snapshot.remain_time_valid &&
        snapshot.remain_capacity_valid && snapshot.parameters_valid);
    assert(snapshot.record_time == 12 && snapshot.remain_time == 90 && snapshot.remain_capacity == 128000);
    assert(!strcmp(snapshot.parameters, "4K 16:9 60"));
    next_report = report; confirm_record = true;
    assert(dji_rs_sdk_set_recording(false) == 0);
    dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.recording_valid && !snapshot.recording && record_commands == 1);
    confirm_record = false;
    camera_status_callback(&report);
    assert(dji_rs_sdk_set_recording(false) == -3 && record_commands == 2); /* ACK alone is insufficient. */
    dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.recording_valid);
    assert(dji_rs_sdk_set_recording(false) == -1 && record_commands == 2);
    record_result = -1; camera_status_callback(&report);
    assert(dji_rs_sdk_set_recording(false) == -2 && record_commands == 3);
    record_result = 2; camera_status_callback(&report);
    assert(dji_rs_sdk_set_recording(false) == 2 && record_commands == 4);
    record_result = 0; camera_status_callback(&report); drop_link = true;
    assert(dji_rs_sdk_set_recording(false) == -3 && record_commands == 5);
    drop_link = false; link = PROTOCOL_CONNECTED; clock_ms = 0;
    camera_status_callback(&report);
    clock_ms = 5000; dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.valid && !snapshot.remain_time_valid && !snapshot.remain_capacity_valid);
    assert(!snapshot.power_on && dji_rs_sdk_resubscribe());
    dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.valid && !snapshot.recording_valid && dji_rs_sdk_set_recording(false) == -1);
    assert(record_commands == 5);
    report.power_mode = 3;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.valid && snapshot.sleeping && !snapshot.power_on && !snapshot.recording_valid);
    report.power_mode = 255;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.valid && !snapshot.sleeping && !snapshot.power_on && !snapshot.recording_valid);
    report.power_mode = 0;
    camera_status_callback(&report); link = 0; dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.valid && !snapshot.parameters_valid);
    link = PROTOCOL_CONNECTED;

    report.camera_mode = CAMERA_MODE_PHOTO;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.record_time_valid && !snapshot.remain_time_valid && !snapshot.parameters_valid);
    assert(snapshot.valid && !snapshot.recording_valid && dji_rs_sdk_set_recording(false) == -1);
    report.camera_mode = CAMERA_MODE_NORMAL; report.camera_status = CAMERA_STATUS_PRE_RECORDING;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.recording && !snapshot.recording_valid && dji_rs_sdk_set_recording(true) == -1);
    report.camera_status = 255;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.recording_valid);
    report.camera_status = CAMERA_STATUS_PHOTO_OR_RECORDING;
    report.camera_mode = CAMERA_MODE_SLOW_MOTION;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.record_time_valid && !snapshot.parameters_valid); // FPS field is a multiplier here.
    report.camera_mode = 255;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.record_time_valid && !snapshot.parameters_valid);
    report.camera_mode = CAMERA_MODE_NORMAL; report.fps_idx = 255;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.parameters_valid);
    report.fps_idx = FPS_240; report.video_resolution = VIDEO_RESOLUTION_2K_16_9;
    report.remain_time = report.remain_capacity = UINT32_MAX;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.parameters_valid && strlen(snapshot.parameters) <= 16);
    assert(!snapshot.remain_time_valid && !snapshot.remain_capacity_valid);

    report.camera_mode = CAMERA_MODE_PANORAMIC_VIDEO_360;
    report.eis_mode = 3; report.user_mode = 5;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.recording_valid && snapshot.recording && !snapshot.parameters_valid);
    assert(snapshot.preset_valid && snapshot.preset == 5 && !strcmp(snapshot.eis, "RS+"));
    new_camera_status_push_command_frame extended = {.type_mode_name = 1, .type_mode_param = 2,
        .mode_name_length = 20, .mode_param_length = 20};
    memset(extended.mode_name, 'N', sizeof(extended.mode_name));
    memset(extended.mode_param, 'P', sizeof(extended.mode_param));
    new_camera_status_callback(&extended); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.parameters_valid && strlen(snapshot.parameters) == 20 && snapshot.mode[20] == 0);
    clock_ms += 500; camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.parameters_valid && snapshot.mode[0] == 'N' && snapshot.parameters[0] == 'P');
    clock_ms += 4500; dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.valid && !snapshot.parameters_valid && !strcmp(snapshot.mode, "360 VIDEO"));
    extended.mode_name[0] = 1;
    new_camera_status_callback(&extended); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.parameters_valid && !strcmp(snapshot.mode, "360 VIDEO"));
    extended.mode_name[0] = 'N';
    extended.mode_param_length = 255;
    new_camera_status_callback(&extended); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.parameters_valid);
    extended.mode_param_length = 20;
    new_camera_status_callback(&extended);
    report.camera_mode = CAMERA_MODE_PANORAMIC_PHOTO_360;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.parameters_valid && !snapshot.video_mode && !snapshot.recording_valid);
    assert(dji_rs_sdk_set_recording(false) == -1);
    const uint8_t video_modes[] = {CAMERA_MODE_PANORAMIC_VIDEO_360, CAMERA_MODE_BOOST_VIDEO_360,
        CAMERA_MODE_PANORAMIC_SUPERNIGHT_360, CAMERA_MODE_SINGLE_LENS_SUPERNIGHT_360, CAMERA_MODE_HYPERLAPSE_360};
    report.camera_status = CAMERA_STATUS_LIVE_STREAMING;
    confirm_record = true;
    for (unsigned i = 0; i < sizeof(video_modes); i++) {
        report.camera_mode = video_modes[i];
        next_report = report; camera_status_callback(&report);
        assert(dji_rs_sdk_set_recording(true) == 0 && dji_rs_sdk_set_recording(false) == 0);
    }
    report.power_mode = 3; report.eis_mode = 255; report.user_mode = 6;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.sleeping && !snapshot.recording_valid && !snapshot.eis[0] && !snapshot.preset_valid);
    assert(dji_rs_sdk_set_recording(true) == -1);
    report.power_mode = 0; report.camera_status = CAMERA_STATUS_PRE_RECORDING;
    camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.pre_recording && !snapshot.recording_valid && !snapshot.record_time_valid);
    report.camera_status = CAMERA_STATUS_LIVE_STREAMING;
    /* The zero-space guard belongs at the actual command boundary too.
     * A status push may have arrived since the controller queued a start. */
    unsigned baseline = record_commands;
    report.remain_capacity = report.remain_time = 0;
    camera_status_callback(&report);
    dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.remain_capacity_valid && !snapshot.storage_valid);
    assert(camera_storage_warnings(CAMERA_PROTOCOL_DJI_RSDK, &snapshot) == CAMERA_WARN_CHECK_STORAGE);
    assert(dji_rs_sdk_set_recording(true) == -1 && record_commands == baseline);
    report.remain_capacity = 12000; report.remain_time = 120;
    camera_status_callback(&report); next_report = report;
    assert(dji_rs_sdk_set_recording(true) == 0 && record_commands == baseline + 1);
    report.remain_capacity = report.remain_time = 0;
    report.camera_status = CAMERA_STATUS_PHOTO_OR_RECORDING;
    camera_status_callback(&report); next_report = report;
    assert(dji_rs_sdk_set_recording(false) == 0 && record_commands == baseline + 2);
    report.camera_status = CAMERA_STATUS_LIVE_STREAMING;
    report.remain_capacity = report.remain_time = UINT32_MAX;
    report.temp_over = 3; camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.temperature_valid && snapshot.temperature == 3 && snapshot.mode_valid && snapshot.video_mode);
    assert(dji_rs_sdk_set_recording(true) == -1);
    report.camera_status = CAMERA_STATUS_PHOTO_OR_RECORDING;
    next_report = report; camera_status_callback(&report);
    assert(dji_rs_sdk_set_recording(false) == 0); /* Hot cameras may still need a STOP. */
    report.temp_over = 255; camera_status_callback(&report); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.temperature_valid);
    dji_rs_sdk_reset(); dji_rs_sdk_get_snapshot(&snapshot);
    assert(!snapshot.valid && !snapshot.record_time_valid && !snapshot.remain_capacity_valid);
    clock_ms = UINT32_MAX - 1000;
    camera_status_callback(&report); clock_ms = 1000; dji_rs_sdk_get_snapshot(&snapshot);
    assert(snapshot.valid); // Tick wrap does not invalidate a recent report.
    puts("DJI R SDK actual callback, field units, unknown mode, stale data and invalidation tests passed.");
    return 0;
}
