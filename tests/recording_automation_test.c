#include <assert.h>
#include <stdio.h>
#include "betaflight/bf_control.h"

static void offline_user_stop(void)
{
    rr_settings_t s = rr_settings_defaults(40);
    {
        bf_automation_t p = {0};
        bf_mode_status_t m = {0};
        camera_controller_state_t c = {.phase = CAMERA_PHASE_READY, .recording_valid = true,
            .warnings = CAMERA_WARN_CHECK_STORAGE};
#define STORAGE_STEP(t) bf_automation_step(&p, (t), true, &m, &s, &c)
        assert(STORAGE_STEP(0) == BF_RECORD_NONE && STORAGE_STEP(200) == BF_RECORD_NONE);
        m.active = true;
        assert(STORAGE_STEP(300) == BF_RECORD_NONE && STORAGE_STEP(500) == BF_RECORD_NONE);
        c.warnings = 0;
        assert(STORAGE_STEP(600) == BF_RECORD_START);
        c.recording = true;
        c.warnings = CAMERA_WARN_SD_ERROR;
        assert(STORAGE_STEP(700) == BF_RECORD_NONE);
        m.active = false;
        assert(STORAGE_STEP(800) == BF_RECORD_NONE && STORAGE_STEP(1000) == BF_RECORD_STOP);
#undef STORAGE_STEP
    }
    enum {
        BLE_ONLY, MSP_LOST, FAILSAFE, RESUME_HIGH, MANUAL_START, ALREADY_STOPPED,
        SAVING, SHORT_LOW, NEW_HIGH, STALE_STATUS, STOP_IN_FLIGHT, CASE_COUNT
    };
    for (unsigned scenario = 0; scenario < CASE_COUNT; ++scenario) {
        bf_automation_t p = {0};
        bf_mode_status_t m = {0};
        camera_controller_state_t c = {.phase = CAMERA_PHASE_READY, .recording_valid = true};
#define USER_STEP(t) bf_automation_step(&p, (t), true, &m, &s, &c)
        assert(USER_STEP(0) == BF_RECORD_NONE && USER_STEP(200) == BF_RECORD_NONE);
        m.active = true;
        assert(USER_STEP(300) == BF_RECORD_NONE && USER_STEP(500) == BF_RECORD_START);
        c.recording = true;
        c.phase = CAMERA_PHASE_RECONNECTING;
        m.active = false;
        assert(USER_STEP(700) == BF_RECORD_NONE && USER_STEP(899) == BF_RECORD_NONE);
        assert(!p.intent_valid);
        if (scenario != SHORT_LOW) {
            assert(USER_STEP(900) == BF_RECORD_NONE);
            assert(p.intent_valid && !p.target && !p.attempted);
        }
        if (scenario == BLE_ONLY) {
            c.phase = CAMERA_PHASE_READY;
            assert(USER_STEP(1000) == BF_RECORD_STOP);
            continue;
        }
        if (scenario == NEW_HIGH) {
            m.active = true;
            assert(USER_STEP(1000) == BF_RECORD_NONE && p.intent_valid);
            c.phase = CAMERA_PHASE_READY;
            assert(USER_STEP(1199) == BF_RECORD_NONE && p.intent_valid);
            assert(USER_STEP(1200) == BF_RECORD_NONE && !p.intent_valid);
            continue;
        }
        /* A valid failsafe frame and a missing frame both suspend delivery. */
        bool valid_frame = scenario == FAILSAFE;
        m.failsafe = valid_frame;
        assert(bf_automation_step(&p, 1000, valid_frame, &m, &s, &c) == BF_RECORD_NONE);
        if (scenario != SHORT_LOW) assert(p.intent_valid && !p.target);
        m.failsafe = false;
        c.phase = CAMERA_PHASE_READY;
        if (scenario == RESUME_HIGH) m.active = true;
        if (scenario == MANUAL_START) bf_automation_manual(&p, 1050, true);
        if (scenario == ALREADY_STOPPED) c.recording = false;
        if (scenario == SAVING) c.saving = true;
        if (scenario == STALE_STATUS) c.recording_valid = false;
        if (scenario == STOP_IN_FLIGHT) c.command_pending = true;
        assert(USER_STEP(1100) == BF_RECORD_NONE && USER_STEP(1299) == BF_RECORD_NONE);
        if (scenario == MSP_LOST || scenario == FAILSAFE) {
            assert(USER_STEP(1300) == BF_RECORD_STOP);
            assert(USER_STEP(1310) == BF_RECORD_NONE);
            c.recording = false;
            assert(USER_STEP(1400) == BF_RECORD_NONE && !p.intent_valid);
        } else if (scenario == SAVING || scenario == STALE_STATUS || scenario == STOP_IN_FLIGHT) {
            assert(USER_STEP(1300) == BF_RECORD_NONE && p.intent_valid);
            assert(USER_STEP(30000) == BF_RECORD_NONE && p.intent_valid);
            c.saving = c.command_pending = false;
            c.recording_valid = true;
            if (scenario == STOP_IN_FLIGHT) c.recording = false;
            assert(USER_STEP(30100) == (c.recording ? BF_RECORD_STOP : BF_RECORD_NONE));
        } else {
            assert(USER_STEP(1300) == BF_RECORD_NONE && !p.intent_valid);
            c.recording = true;
            assert(USER_STEP(30000) == BF_RECORD_NONE);
        }
#undef USER_STEP
    }
}

/* A standby report ends the previous clip even during the post-flight delay. */
static void clip_changed_during_countdown(void)
{
    rr_settings_t s = rr_settings_defaults(40);
    s.record_mode = RR_RECORD_ARM;
    bf_automation_t p = {0};
    bf_mode_status_t m = {.arm_valid = true, .armed = true};
    camera_controller_state_t c = {.phase = CAMERA_PHASE_READY, .recording_valid = true,
        .recording = true, .protocol = CAMERA_PROTOCOL_GOPRO};
    assert(bf_automation_step(&p, 0, true, &m, &s, &c) == BF_RECORD_NONE);
    assert(bf_automation_step(&p, 200, true, &m, &s, &c) == BF_RECORD_NONE);
    m.armed = false;
    assert(bf_automation_step(&p, 400, true, &m, &s, &c) == BF_RECORD_NONE);
    assert(bf_automation_step(&p, 600, true, &m, &s, &c) == BF_RECORD_NONE);
    assert(bf_stop_delay_remaining(&p, 600, &s) == 5);
    c.recording = false;
    assert(bf_automation_step(&p, 900, true, &m, &s, &c) == BF_RECORD_NONE);
    c.recording = true;
    assert(bf_automation_step(&p, 5600, true, &m, &s, &c) == BF_RECORD_NONE);
}

static void rearm_matrix(void)
{
    const camera_protocol_t cameras[] = {CAMERA_PROTOCOL_GOPRO, CAMERA_PROTOCOL_DJI_RSDK,
        CAMERA_PROTOCOL_DJI_ACTION2, CAMERA_PROTOCOL_DJI_NANO};
    const uint8_t delays[] = {0, 2, 5, 30};
    for (unsigned i = 0; i < sizeof(cameras) / sizeof(cameras[0]); ++i)
    for (unsigned j = 0; j < sizeof(delays); ++j)
    for (int combi = 0; combi < 2; ++combi)
    for (int when = -1; when <= 1; ++when) {
        rr_settings_t s = rr_settings_defaults(40);
        s.record_mode = combi ? RR_RECORD_COMBI : RR_RECORD_ARM;
        s.stop_delay_seconds = delays[j];
        bf_automation_t p = {.stop_review = true};
        bf_mode_status_t m = {.arm_valid = true};
        camera_controller_state_t c = {.protocol = cameras[i], .phase = CAMERA_PHASE_READY,
            .recording = true, .recording_valid = true};
#define FLIGHT(t) bf_automation_step(&p, (t), true, &m, &s, &c)
        assert(FLIGHT(0) == BF_RECORD_NONE && FLIGHT(200) == BF_RECORD_NONE && p.stop_review);
        m.armed = true;
        assert(FLIGHT(300) == BF_RECORD_NONE && FLIGHT(499) == BF_RECORD_NONE && p.stop_review);
        assert(FLIGHT(500) == BF_RECORD_NONE && !p.stop_review);
        m.armed = false;
        assert(FLIGHT(600) == BF_RECORD_NONE);
        uint32_t deadline = 800 + 1000U * delays[j];
        if (delays[j]) assert(FLIGHT(800) == BF_RECORD_NONE);
        /* A disarm that is still valid at expiry must produce one real STOP.
         * If the first re-arm sample wins the race, even by 1 ms, keep REC. */
        if (when > 0) {
            assert(FLIGHT(deadline) == BF_RECORD_STOP);
            c.command_pending = true;
        }
        uint32_t next = deadline + when;
        m.armed = true;
        assert(FLIGHT(next) == BF_RECORD_NONE && FLIGHT(next + 199) == BF_RECORD_NONE);
        assert(FLIGHT(next + 200) == BF_RECORD_NONE && !p.stop_delay_active);
        if (when > 0) {
            c.command_pending = c.recording = false;
            assert(FLIGHT(next + 300) == BF_RECORD_START);
            c.recording = true;
        }
        assert(FLIGHT(next + 35000) == BF_RECORD_NONE && c.recording);
#undef FLIGHT
    }
}

static void review_lifecycle(void)
{
    rr_settings_t s = rr_settings_defaults(40);
    s.record_mode = RR_RECORD_ARM;
    bf_automation_t p = {.stop_review = true};
    bf_mode_status_t m = {.arm_valid = true};
    camera_controller_state_t c = {.phase = CAMERA_PHASE_READY, .protocol = CAMERA_PROTOCOL_GOPRO};
    assert(bf_automation_step(&p, 0, true, &m, &s, &c) == BF_RECORD_NONE && p.stop_review);
    c.recording_valid = c.saving = true;
    assert(bf_automation_step(&p, 200, true, &m, &s, &c) == BF_RECORD_NONE && p.stop_review);
    c.saving = false;
    c.command_pending = true;
    assert(bf_automation_step(&p, 500, true, &m, &s, &c) == BF_RECORD_NONE && p.stop_review);
    c.command_pending = false;
    c.recording = true;
    m.armed = m.failsafe = true;
    assert(bf_automation_step(&p, 31000, true, &m, &s, &c) == BF_RECORD_NONE && p.stop_review);
    m.armed = m.failsafe = false;
    bf_automation_manual(&p, 31100, false);
    assert(!p.stop_review);
    c.recording = false;
    assert(bf_automation_step(&p, 31200, true, &m, &s, &c) == BF_RECORD_NONE && !p.intent_valid);
    p = (bf_automation_t){.stop_review = true};
    s.record_mode = RR_RECORD_BUTTON;
    c.recording = true;
    assert(bf_automation_step(&p, 0, true, &m, &s, &c) == BF_RECORD_NONE);
    assert(bf_automation_step(&p, 200, true, &m, &s, &c) == BF_RECORD_NONE);
    m.active = true;
    assert(bf_automation_step(&p, 300, true, &m, &s, &c) == BF_RECORD_NONE);
    assert(bf_automation_step(&p, 500, true, &m, &s, &c) == BF_RECORD_STOP && !p.stop_review);
}

static void diagnostic_edges(void)
{
    bf_automation_t p = {0};
    bf_mode_status_t m = {.arm_valid=true, .armed=true};
    rr_settings_t s = rr_settings_defaults(40);
    camera_controller_state_t c = {.recording_valid=true, .phase=CAMERA_PHASE_READY};
    s.record_mode = RR_RECORD_ARM;
    assert(bf_automation_step(&p, 0, true, &m, &s, &c) == BF_RECORD_NONE);
    assert(bf_automation_step(&p, 200, true, &m, &s, &c) == BF_RECORD_START && !p.start_retry);
    assert(bf_automation_step(&p, 20199, true, &m, &s, &c) == BF_RECORD_NONE && !p.start_retry);
    assert(bf_automation_step(&p, 20200, true, &m, &s, &c) == BF_RECORD_START && p.start_retry);
    assert(bf_automation_step(&p, 20201, true, &m, &s, &c) == BF_RECORD_NONE && !p.start_retry);
    s.record_mode = RR_RECORD_BUTTON;
    p = (bf_automation_t){0};
    c.warnings = CAMERA_WARN_SD_FULL;
    assert(bf_automation_step(&p, 0, true, &m, &s, &c) == BF_RECORD_NONE);
    assert(bf_automation_step(&p, 200, true, &m, &s, &c) == BF_RECORD_NONE);
    m.active = true;
    assert(bf_automation_step(&p, 300, true, &m, &s, &c) == BF_RECORD_NONE && !p.button_blocked);
    assert(bf_automation_step(&p, 500, true, &m, &s, &c) == BF_RECORD_NONE && p.button_blocked);
    c.warnings = 0;
    assert(bf_automation_step(&p, 501, true, &m, &s, &c) == BF_RECORD_NONE && !p.button_blocked);
}

int main(void)
{
    diagnostic_edges();
    clip_changed_during_countdown();
    rearm_matrix();
    review_lifecycle();
    offline_user_stop();
    rr_settings_t s = rr_settings_defaults(40), decoded = s;
    assert(rr_control_decode(rr_control_encode(&s), &decoded));
    assert(decoded.record_mode == RR_RECORD_USER && decoded.stop_delay_seconds == 5);
    for (unsigned mode = RR_RECORD_USER; mode <= RR_RECORD_OFF; ++mode)
        for (unsigned delay = 0; delay <= 30; ++delay) {
            s.record_mode = (rr_record_mode_t)mode; s.stop_delay_seconds = (uint8_t)delay;
            s.low_remaining_seconds = 3600;
            assert(rr_control_decode(rr_control_encode(&s), &decoded));
            assert(decoded.record_mode == s.record_mode && decoded.stop_delay_seconds == delay &&
                   decoded.low_remaining_seconds == 3600);
        }
    assert(!rr_control_decode(0x02000000, &decoded));
    assert(!rr_control_decode(0x01800000, &decoded));
    assert(!rr_control_decode(0x01000007, &decoded));
    assert(!rr_control_decode(0x010000f8, &decoded));
    s = rr_settings_defaults(40); s.record_mode = RR_RECORD_ARM;
    bf_automation_t p = {0};
    bf_mode_status_t m = {.arm_valid = true};
    camera_controller_state_t c = {.phase = CAMERA_PHASE_READY, .recording_valid = true};
#define STEP(t) bf_automation_step(&p, (t), true, &m, &s, &c)
    assert(STEP(0) == BF_RECORD_NONE && STEP(200) == BF_RECORD_NONE);
    m.armed = true;
    assert(STEP(300) == BF_RECORD_NONE && STEP(499) == BF_RECORD_NONE);
    assert(STEP(500) == BF_RECORD_START);
    assert(STEP(600) == BF_RECORD_NONE); /* No blind retry after ACK/timeout. */
    assert(STEP(20499) == BF_RECORD_NONE && STEP(20500) == BF_RECORD_START);
    c.recording = true;
    m.armed = false;
    assert(STEP(21000) == BF_RECORD_NONE && STEP(21200) == BF_RECORD_NONE);
    assert(bf_stop_delay_remaining(&p, 21200, &s) == 5);
    assert(STEP(26000) == BF_RECORD_NONE);
    /* Re-arm arriving at the countdown boundary suppresses STOP while debouncing. */
    m.armed = true;
    assert(STEP(26200) == BF_RECORD_NONE && STEP(26400) == BF_RECORD_NONE);
    assert(!p.stop_delay_active);
    m.armed = false;
    assert(STEP(27000) == BF_RECORD_NONE && STEP(27200) == BF_RECORD_NONE);
    m.failsafe = true;
    assert(STEP(33000) == BF_RECORD_NONE); /* never STOP during failsafe */
    m.failsafe = false;
    assert(STEP(33100) == BF_RECORD_NONE);
    c.warnings = CAMERA_WARN_SD_FULL;
    assert(STEP(33300) == BF_RECORD_STOP);
    c.recording = false;
    assert(STEP(33400) == BF_RECORD_NONE && !p.intent_valid);
    /* Boot while armed, camera connects late; Off and auto_record=false are respected. */
    p = (bf_automation_t){0}; m.armed = true; c.phase = CAMERA_PHASE_RECONNECTING;
    assert(STEP(0) == BF_RECORD_NONE && STEP(200) == BF_RECORD_NONE);
    c.phase = CAMERA_PHASE_READY;
    assert(STEP(250) == BF_RECORD_NONE); /* ARM waits for storage recovery. */
    c.warnings = 0;
    assert(STEP(300) == BF_RECORD_START);
    bf_automation_manual(&p, 400, false);
    assert(STEP(400) == BF_RECORD_NONE && STEP(30000) == BF_RECORD_NONE);
    p = (bf_automation_t){0}; s.auto_record = false;
    assert(STEP(0) == BF_RECORD_NONE && STEP(200) == BF_RECORD_NONE);
    s.record_mode = RR_RECORD_OFF;
    assert(STEP(300) == BF_RECORD_NONE);
    /* Button: LOW baseline, press/release/press; no deferred toggle on stale state. */
    p = (bf_automation_t){0}; s = rr_settings_defaults(40); s.record_mode = RR_RECORD_BUTTON;
    m.active = true;
    assert(STEP(0) == BF_RECORD_NONE && STEP(200) == BF_RECORD_NONE);
    m.active = false; assert(STEP(300) == BF_RECORD_NONE && STEP(500) == BF_RECORD_NONE);
    m.active = true; assert(STEP(600) == BF_RECORD_NONE && STEP(800) == BF_RECORD_START);
    c.recording = true; assert(STEP(900) == BF_RECORD_NONE);
    m.active = false; assert(STEP(1000) == BF_RECORD_NONE && STEP(1200) == BF_RECORD_NONE);
    m.active = true; assert(STEP(1300) == BF_RECORD_NONE && STEP(1500) == BF_RECORD_STOP);
    c.recording = false; assert(STEP(1600) == BF_RECORD_NONE);
    m.active = false; assert(STEP(1700) == BF_RECORD_NONE && STEP(1900) == BF_RECORD_NONE);
    c.warnings = CAMERA_WARN_SD_BUSY;
    m.active = true; assert(STEP(2000) == BF_RECORD_NONE && STEP(2200) == BF_RECORD_NONE);
    c.warnings = 0;
    assert(STEP(2500) == BF_RECORD_NONE); /* A blocked button press must not start later. */
    /* COMBI manual stop remains stopped while armed; delay button cancels the stop. */
    p = (bf_automation_t){0}; s.record_mode = RR_RECORD_COMBI;
    m.armed = true; m.active = false;
    assert(STEP(0) == BF_RECORD_NONE && STEP(200) == BF_RECORD_START);
    c.recording = true; assert(STEP(400) == BF_RECORD_NONE);
    m.active = true; assert(STEP(500) == BF_RECORD_NONE && STEP(700) == BF_RECORD_STOP);
    c.recording = false; assert(STEP(800) == BF_RECORD_NONE && STEP(30000) == BF_RECORD_NONE);
    m.active = false; assert(STEP(30100) == BF_RECORD_NONE && STEP(30300) == BF_RECORD_NONE);
    c.recording = true; m.armed = false;
    assert(STEP(30400) == BF_RECORD_NONE && STEP(30600) == BF_RECORD_NONE);
    m.active = true;
    assert(STEP(30700) == BF_RECORD_NONE && STEP(30900) == BF_RECORD_NONE);
    assert(!p.stop_delay_active && STEP(40000) == BF_RECORD_NONE);
    /* Millisecond rollover and zero delay. */
    p = (bf_automation_t){0}; s.record_mode = RR_RECORD_ARM; s.stop_delay_seconds = 0;
    m.armed = true;
    assert(STEP(UINT32_MAX - 300) == BF_RECORD_NONE && STEP(UINT32_MAX - 100) == BF_RECORD_NONE);
    m.armed = false;
    assert(STEP(UINT32_MAX - 50) == BF_RECORD_NONE && STEP(150) == BF_RECORD_STOP);
    /* Neither a matching protocol nor REC proves the old clip is still running. */
    p = (bf_automation_t){.stop_review = true}; s.stop_delay_seconds = 5; m.armed = false;
    assert(STEP(1000) == BF_RECORD_NONE && STEP(1200) == BF_RECORD_NONE);
    assert(!bf_stop_delay_remaining(&p, 1200, &s) && p.stop_review);
    assert(STEP(2999) == BF_RECORD_NONE && STEP(3000) == BF_RECORD_NONE);
    m.armed = true;
    assert(STEP(4000) == BF_RECORD_NONE && STEP(4200) == BF_RECORD_NONE);
    assert(p.target && !p.stop_delay_active && !p.stop_review);
    /* Disabling automatic STOP keeps recording across DISARM independently of START. */
    p = (bf_automation_t){0}; s.auto_stop = false; m.armed = true; c.recording = true;
    assert(STEP(0) == BF_RECORD_NONE && STEP(200) == BF_RECORD_NONE);
    m.armed = false;
    assert(STEP(300) == BF_RECORD_NONE && STEP(500) == BF_RECORD_NONE && STEP(60000) == BF_RECORD_NONE);
    assert(!p.stop_delay_active && !p.intent_valid);
    /* Maximum delay is honored at the exact boundary, not just accepted by the codec. */
    p = (bf_automation_t){0}; s.auto_stop = true; s.stop_delay_seconds = 30; m.armed = true;
    assert(STEP(0) == BF_RECORD_NONE && STEP(200) == BF_RECORD_NONE);
    m.armed = false;
    assert(STEP(300) == BF_RECORD_NONE && STEP(500) == BF_RECORD_NONE);
    assert(bf_stop_delay_remaining(&p, 500, &s) == 30);
    assert(STEP(30499) == BF_RECORD_NONE && STEP(30500) == BF_RECORD_STOP);
    /* A failed USER stop must not fire again after the pilot returns to high. */
    s = rr_settings_defaults(40);
    p = (bf_automation_t){0}; m.active = false; c.recording = true;
    assert(STEP(0) == BF_RECORD_NONE && STEP(200) == BF_RECORD_NONE);
    m.active = true;
    assert(STEP(300) == BF_RECORD_NONE && STEP(500) == BF_RECORD_NONE);
    m.active = false;
    assert(STEP(600) == BF_RECORD_NONE && STEP(800) == BF_RECORD_STOP && p.intent_valid);
    m.active = true;
    assert(STEP(20800) == BF_RECORD_NONE && p.intent_valid);
    assert(STEP(21000) == BF_RECORD_NONE && !p.intent_valid && STEP(42000) == BF_RECORD_NONE);
    /* Cancel a durable stop while disconnected, then let a later BOOT command win. */
    m.active = false;
    assert(STEP(42100) == BF_RECORD_NONE && STEP(42300) == BF_RECORD_STOP);
    c.phase = CAMERA_PHASE_RECONNECTING; m.active = true;
    assert(STEP(42400) == BF_RECORD_NONE && STEP(42600) == BF_RECORD_NONE);
    assert(!p.intent_valid && p.user.pending);
    bf_automation_manual(&p, 42700, false);
    c.phase = CAMERA_PHASE_READY; c.recording = false;
    assert(STEP(42800) == BF_RECORD_NONE && !p.user.pending && !p.intent_valid);
    /* High at boot is not permission to operate the shutter. */
    p = (bf_automation_t){.stop_review = true}; c.recording = true;
    assert(STEP(0) == BF_RECORD_NONE && STEP(200) == BF_RECORD_NONE && p.stop_review);
    m.active = false;
    assert(STEP(300) == BF_RECORD_NONE && STEP(500) == BF_RECORD_NONE && p.stop_review);
    m.active = true;
    assert(STEP(600) == BF_RECORD_NONE && STEP(800) == BF_RECORD_NONE && !p.stop_review);
    m.active = false;
    assert(STEP(900) == BF_RECORD_NONE && STEP(1100) == BF_RECORD_STOP);
    puts("Recording automation: ARM, delay/rearm, failsafe, late connection, manual override, Button/Combi, persisted stop and rollover passed.");
    return 0;
}
