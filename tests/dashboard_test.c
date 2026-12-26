#include <string.h>
#include "../main/ui/dashboard.c"
int main(void)
{
    dashboard_init();
    camera_controller_state_t state = {.phase = CAMERA_PHASE_READY, .protocol = CAMERA_PROTOCOL_DJI_RSDK,
        .recording = true, .snapshot = {.valid = true, .recording = true}};
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "STATUS UNKNOWN")); // Photo/shutter data is not a video REC.
    assert(!s_help_label->text[0]);
    state.recording = false; state.snapshot.recording = false;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "STATUS UNKNOWN")); // Unknown is not standby either.
    state.recording_valid = true; state.command_pending = true;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "WAITING CAMERA..."));
    state.command_pending = false; state.saving = true;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "CAMERA BUSY"));
    assert(!s_help_label->text[0]);
    state.saving = false; state.recording = true;
    state.snapshot.record_time_valid = true; state.snapshot.record_time = 12;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "REC  00:12"));
    assert(!strcmp(s_help_label->text, "PRESS BOOT TO STOP"));
    state.stop_delay_remaining = 5;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "STOP IN 5 SECONDS"));
    state.stop_delay_remaining = 0;
    state.stop_review = true;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "!REC STILL ON"));
    assert(!strcmp(s_detail_label->text, "CHECK CLIP / STOP MANUALLY"));
    state.stop_review = false;
    state.protocol = CAMERA_PROTOCOL_DJI_NANO;
    dashboard_refresh(&state, false);
    assert(strstr(s_connection_label->text, "NANO") && strstr(s_detail_label->text, "INT --"));
    state.protocol = CAMERA_PROTOCOL_DJI_ACTION2; state.snapshot.record_time_estimated = true;
    state.snapshot.parameters_valid = true; strcpy(state.snapshot.parameters, "4K60 4:3");
    state.snapshot.remain_time_valid = true; state.snapshot.remain_time = 3780;
    state.snapshot.remain_capacity_valid = true; state.snapshot.remain_capacity = 12000;
    state.snapshot.total_capacity_valid = true; state.snapshot.total_capacity = 64000;
    state.battery_valid = true; state.snapshot.battery = 87;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "REC  ~00:12"));
    assert(strstr(s_spec_label->text, "4K60 4:3"));
    assert(!strcmp(s_detail_label->text, "BAT 87%   REM 1:03:00\nFREE 12000MB / 64000MB"));
    state.snapshot.starting = true; state.recording_valid = false; state.command_pending = true;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "REC STARTING") && !s_help_label->text[0]);
    state.snapshot.starting = false; state.recording_valid = true; state.command_pending = false;
    state.warnings = CAMERA_WARN_SD_FULL;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "!SD FULL"));
    state.warnings = CAMERA_WARN_CHECK_STORAGE;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "!CHECK STORAGE"));
    assert(!strcmp(s_spec_label->text, "CAMERA IS RECORDING") && camera_can_request_recording(&state));
    state.record_result = CAMERA_RECORD_STOP_FAILED;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "!NOT STOPPED"));
    state.protocol = CAMERA_PROTOCOL_DJI_RSDK; state.warnings = 0; state.record_result = CAMERA_RECORD_OK;
    state.recording = false;
    dashboard_refresh(&state, false);
    assert(strstr(s_record_label->text, "STANDBY"));
    assert(!strcmp(s_help_label->text, "PRESS BOOT TO RECORD"));
    dashboard_refresh(&state, true);
    assert(!strcmp(s_help_label->text, "MAINTENANCE ACTIVE"));
    state.snapshot.valid = false; state.recording_valid = false;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "--  NOT READY  --"));
    state.phase = CAMERA_PHASE_LINK_PAUSED;
    dashboard_refresh(&state, false);
    assert(!strcmp(s_record_label->text, "CAMERA LINK DISABLED"));
    assert(!strcmp(s_spec_label->text, "RESUME TO CONNECT")); // Clearing pairings also enables Link Pause.
    assert(!strcmp(s_help_label->text, "HOLD BOOT TO RESUME"));
    state.phase = CAMERA_PHASE_ACTION2_SESSION; state.protocol = CAMERA_PROTOCOL_DJI_ACTION2;
    dashboard_refresh(&state, false);
    assert(strstr(s_help_label->text, "RETRY PAIRING"));
    dashboard_wifi("RotorREC", "test-pass");
    assert(!strcmp(s_help_label->text, "HOLD BOOT TO EXIT"));
    assert(!strcmp(s_detail_label->text, "http://192.168.4.1"));
    puts("LCD text: unknown/photo, pending, busy, confirmed recording, stale and paused states passed.");
    return 0;
}
