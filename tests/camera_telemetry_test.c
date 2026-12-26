#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "camera/camera_telemetry.h"
#include "betaflight/bf_control.h"
#include "ui/status_indicator.h"

static void storage_guards(void)
{
    rr_settings_t settings = rr_settings_defaults(40);
    settings.heads_up_warnings = false;
    settings.low_remaining_seconds = 0;
    rr_osd_layout_t layout = {.version = 1, .rows = {"SAFE"}};
    for (int p = CAMERA_PROTOCOL_DJI_RSDK; p <= CAMERA_PROTOCOL_DJI_NANO; ++p) {
        camera_telemetry_t m = {0};
        camera_controller_state_t s = {.protocol = (camera_protocol_t)p, .phase = CAMERA_PHASE_READY,
            .recording_valid = true, .snapshot = {.valid = true, .remain_capacity_valid = true}};
        camera_telemetry_apply(&m, 0, &settings, &s);
        assert(s.warnings == CAMERA_WARN_CHECK_STORAGE && !camera_can_request_recording(&s));
        bf_osd_state_t osd = {0};
        char lines[4][17];
        s.record_result = CAMERA_RECORD_START_FAILED;
        bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
        assert(!strcmp(lines[0], "!CHECK STORAGE"));
        s.recording = true;
        s.record_result = CAMERA_RECORD_STOP_FAILED;
        assert(camera_can_request_recording(&s) && !strcmp(camera_alert(&s), "!NOT STOPPED"));
        s.record_result = CAMERA_RECORD_OK;
        camera_telemetry_apply(&m, 1, &settings, &s);
        assert(!strcmp(camera_alert(&s), "!CHECK STORAGE") && camera_can_request_recording(&s));
        s.recording = false;
        s.snapshot.remain_capacity = 1;
        camera_telemetry_apply(&m, 2, &settings, &s);
        assert(!s.warnings && camera_can_request_recording(&s));
        s.snapshot.remain_capacity = 0;
        s.snapshot.remain_capacity_valid = false;
        camera_telemetry_apply(&m, 3, &settings, &s);
        assert(!s.warnings && camera_can_request_recording(&s));
        s.snapshot.remain_capacity_valid = true;
        s.phase = CAMERA_PHASE_RECONNECTING;
        camera_telemetry_apply(&m, 4, &settings, &s);
        assert(!s.warnings && !camera_can_request_recording(&s));
    }
    assert(!strcmp(camera_warning_message(CAMERA_WARN_SD_BUSY), "!SD BUSY"));
    assert(!strcmp(camera_warning_message(CAMERA_WARN_SD_CHANGED), "!SD CHANGED"));
}

int main(void)
{
    storage_guards();
    rr_settings_t settings = rr_settings_defaults(40);
    settings.low_battery_percent = 20; settings.low_remaining_seconds = 60;
    camera_telemetry_t m = {0};
    camera_controller_state_t s = {.protocol = CAMERA_PROTOCOL_DJI_ACTION2, .phase = CAMERA_PHASE_READY,
        .recording_valid = true, .recording = true};
    camera_telemetry_apply(&m, 0, &settings, &s);
    assert(!s.snapshot.record_time_valid); /* Booting into REC has no known start. */
    s.recording = false; camera_telemetry_apply(&m, 1, &settings, &s);
    s.recording = true; camera_telemetry_apply(&m, 2, &settings, &s);
    camera_telemetry_apply(&m, 2002, &settings, &s);
    assert(s.snapshot.record_time_valid && s.snapshot.record_time_estimated && s.snapshot.record_time == 2);
    s.recording_valid = false; camera_telemetry_apply(&m, 2500, &settings, &s);
    assert(!s.snapshot.record_time_valid);
    s.recording_valid = true; camera_telemetry_apply(&m, 7002, &settings, &s);
    assert(!s.snapshot.record_time_valid); /* No phantom timer across long unknown state. */
    s.recording = false; camera_telemetry_apply(&m, UINT32_MAX - 20, &settings, &s);
    s.recording = true; camera_telemetry_apply(&m, UINT32_MAX - 10, &settings, &s);
    camera_telemetry_apply(&m, 989, &settings, &s);
    assert(s.snapshot.record_time == 1 && s.snapshot.record_time_valid);
    s.phase = CAMERA_PHASE_RECONNECTING; camera_telemetry_apply(&m, 990, &settings, &s);
    s.phase = CAMERA_PHASE_READY; camera_telemetry_apply(&m, 991, &settings, &s);
    assert(!s.snapshot.record_time_valid);

    s = (camera_controller_state_t){.protocol = CAMERA_PROTOCOL_GOPRO, .phase = CAMERA_PHASE_READY,
        .recording_valid = true, .battery_valid = true, .snapshot = {.valid = true,
        .battery = 20, .remain_time_valid = true, .remain_time = 60,
        .storage_valid = true, .storage = 2, .mode_valid = true, .video_mode = false,
        .temperature_valid = true, .temperature = 1}};
    camera_telemetry_apply(&m, 1000, &settings, &s);
    assert(s.warnings == (CAMERA_WARN_SD_MISSING | CAMERA_WARN_MODE | CAMERA_WARN_HOT |
                          CAMERA_WARN_LOW_TIME | CAMERA_WARN_LOW_BATTERY));
    char lines[4][17]; bf_osd_state_t osd = {0};
    bf_camera_osd_configured(&s, &settings, &osd, lines);
    assert(!strcmp(lines[0], "!NO SD CARD") && status_indicator_select(&s) == INDICATOR_UNCERTAIN);
    s.record_result = CAMERA_RECORD_STOP_FAILED;
    bf_camera_osd_configured(&s, &settings, &osd, lines);
    assert(!strcmp(lines[0], "!NOT STOPPED"));
    s.record_result = CAMERA_RECORD_OK;
    s.snapshot.storage = 0; s.snapshot.video_mode = true;
    settings.heads_up_warnings = false;
    s.snapshot.battery = 22; s.snapshot.remain_time = 69;
    camera_telemetry_apply(&m, 1001, &settings, &s);
    assert(s.warnings == (CAMERA_WARN_LOW_TIME | CAMERA_WARN_LOW_BATTERY));
    s.snapshot.battery = 23; s.snapshot.remain_time = 70;
    s.snapshot.temperature = 2;
    camera_telemetry_apply(&m, 1002, &settings, &s);
    assert(s.warnings == CAMERA_WARN_HOT); /* Blocking heat cannot be hidden. */
    s.snapshot.valid = false; s.battery_valid = false;
    camera_telemetry_apply(&m, 1003, &settings, &s);
    assert(s.warnings == 0);
    s.snapshot.valid = true; s.snapshot.temperature_valid = false;
    s.snapshot.storage_valid = false; s.snapshot.storage = 1;
    camera_telemetry_apply(&m, 1004, &settings, &s);
    assert(s.warnings == 0); /* Unsupported fields never fabricate warnings. */
    rr_osd_layout_t layout = {.version = 1, .rows = {"TEXT {elapsed}", "{mode} {format}", "{battery}", "{space}"}};
    settings.osd_lines = 4; settings.owns_extra_lines = true;
    s.snapshot.record_time_valid = true; s.snapshot.record_time = 75;
    s.snapshot.parameters_valid = true; strcpy(s.snapshot.parameters, "4K 60");
    strcpy(s.snapshot.mode, "VIDEO"); s.snapshot.mode_valid = true;
    assert(rr_osd_layout_valid(&layout));
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "TEXT 01:15") && !strcmp(lines[1], "VIDEO 4K 60"));
    strcpy(layout.rows[3], "{preset} {tags} {eis}");
    s.snapshot.hilights_valid = s.snapshot.preset_valid = true;
    s.snapshot.hilights = 2; s.snapshot.preset = 101;
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[3], "P101 H2 --"));
    s.protocol = CAMERA_PROTOCOL_DJI_RSDK;
    s.snapshot.preset = 1; s.snapshot.hilights_valid = false; strcpy(s.snapshot.eis, "RS+");
    s.snapshot.sleeping = true;
    camera_telemetry_apply(&m, 1050, &settings, &s);
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[3], "C1 H-- RS+") && !strcmp(lines[0], "!WAKE CAMERA"));
    s.snapshot.sleeping = false; s.snapshot.pre_recording = true;
    camera_telemetry_apply(&m, 1060, &settings, &s);
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "!PRE-REC ONLY"));
    s.warnings = CAMERA_WARN_SD_FULL;
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "!SD FULL"));
    s.warnings = 0; s.phase = CAMERA_PHASE_RECONNECTING;
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "TEXT --") && !strcmp(lines[3], "-- H-- --"));
    strcpy(layout.rows[0], "{invalid}"); assert(!rr_osd_layout_valid(&layout));
    strcpy(layout.rows[0], "{state"); assert(!rr_osd_layout_valid(&layout));
    memset(layout.rows[0], 'X', 64); assert(!rr_osd_layout_valid(&layout));
    memset(layout.rows[0], 'X', 63); layout.rows[0][63] = 0;
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(strlen(lines[0]) == 16);
    settings.link_paused = true;
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!lines[0][0] && !lines[3][0]);
    settings.link_paused = false;
    s = (camera_controller_state_t){.phase = CAMERA_PHASE_READY, .recording = true, .recording_valid = true,
        .snapshot = {.valid = true, .record_time_valid = true, .record_time_estimated = true, .record_time = 36000}};
    bf_camera_osd_configured(&s, &settings, &osd, lines);
    assert(strstr(lines[0], "~10:00:00") != NULL); /* Estimate marker cannot truncate the final second digit. */
    s = (camera_controller_state_t){.protocol = CAMERA_PROTOCOL_DJI_NANO, .phase = CAMERA_PHASE_VERIFYING,
                                    .pairing_code = 1256};
    strcpy(layout.rows[0], "{mode}"); strcpy(layout.rows[3], "{space}");
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "NANO PAIR 1256") && !strcmp(lines[1], "CHECK CAMERA"));
    s.phase = CAMERA_PHASE_READY;
    s.snapshot = (camera_snapshot_t){.valid = true, .storage_valid = true, .storage = 1, .remain_capacity_valid = true};
    camera_telemetry_apply(&m, 1070, &settings, &s);
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "!INT FULL") && !strcmp(lines[3], "INT 0MB"));
    s.snapshot.remain_capacity = 4096; s.snapshot.storage = 0;
    camera_telemetry_apply(&m, 1080, &settings, &s);
    bf_camera_osd_configured(&s, &settings, &osd, lines);
    assert(!s.warnings && !strcmp(lines[3], "INT 4096MB"));
    s.protocol = CAMERA_PROTOCOL_DJI_ACTION2;
    s.snapshot = (camera_snapshot_t){.valid = true, .parameters_valid = true, .parameters = "4K60 4:3",
        .remain_capacity_valid = true, .remain_capacity = 12000, .total_capacity_valid = true, .total_capacity = 64000,
        .battery_mv_valid = true, .battery_mv = 4123, .battery_temp_valid = true, .battery_temp_c10 = -5,
        .battery_ma_valid = true, .battery_ma = -615};
    bf_camera_osd_configured(&s, &settings, &osd, lines);
    assert(!strcmp(lines[2], "4K60 4:3") && !strcmp(lines[3], "MEM 12000MB"));
    layout = (rr_osd_layout_t){.version = 1, .rows = {"{format}", "{voltage} {bat_temp}", "{current} {total}", "{space}"}};
    assert(rr_osd_layout_valid(&layout));
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "4K60 4:3") && !strcmp(lines[1], "4.12V -0.5C"));
    assert(!strcmp(lines[2], "-615mA 64000MB") && !strcmp(lines[3], "MEM 12000MB"));
    s.snapshot.starting = true;
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "REC STARTING")); /* Cannot be hidden by a custom first row. */
    s.phase = CAMERA_PHASE_RECONNECTING;
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "FORMAT --") && !strcmp(lines[1], "-- --"));
    assert(!strcmp(lines[2], "-- --") && !strcmp(lines[3], "MEM --"));
    s.phase = CAMERA_PHASE_READY; s.recording_valid = true;
    s.snapshot = (camera_snapshot_t){.mode_valid = true, .photo_mode = true, .mode = "PHOTO"};
    camera_telemetry_apply(&m, 1090, &settings, &s);
    assert(s.warnings == CAMERA_WARN_MODE && !camera_can_request_recording(&s));
    settings.action2_auto_video = true;
    camera_telemetry_apply(&m, 1100, &settings, &s);
    assert(!s.warnings && camera_can_request_recording(&s));
    s.snapshot.storage_valid = true; s.snapshot.storage = 1;
    camera_telemetry_apply(&m, 1110, &settings, &s);
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!camera_can_request_recording(&s) && !strcmp(lines[0], "!STORAGE FULL"));
    /* A custom first row and the four-line elapsed timer must not hide
     * a restored reminder or turn missing telemetry into live REC. */
    s = (camera_controller_state_t){.phase = CAMERA_PHASE_READY, .protocol = CAMERA_PROTOCOL_GOPRO,
        .recording = true, .recording_valid = true, .stop_review = true,
        .snapshot = {.valid = true, .record_time_valid = true, .record_time = 63}};
    layout = (rr_osd_layout_t){.version = 1, .rows = {"CUSTOM", "{state}"}};
    for (int count = 2; count <= 4; count += 2) {
        settings.osd_lines = (uint8_t)count;
        bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
        assert(!strcmp(lines[0], "!REC STILL ON") && !strcmp(lines[1], "!REC STILL ON"));
    }
    s.recording_valid = false;
    bf_camera_osd_configured(&s, &settings, &osd, lines);
    assert(!strcmp(lines[0], "CAM STATUS ?"));
    s.recording_valid = true;
    s.record_result = CAMERA_RECORD_STOP_FAILED;
    bf_camera_osd_layout(&s, &settings, &osd, &layout, lines);
    assert(!strcmp(lines[0], "!NOT STOPPED"));
    puts("Telemetry and OSD: timer, freshness, rollover, warning priority, templates, truncation and invalid input passed.");
    return 0;
}
