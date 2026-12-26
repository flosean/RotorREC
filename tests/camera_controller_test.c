#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#define RR_CONTROLLER_HOST_TEST
#include "../main/camera/camera_controller.c"
#include "../components/dji_camera_sdk/ble/camera_picker.c"

/* Run the real worker synchronously; only RTOS, storage and camera transport are substituted. */
controller_ble_profile_t s_ble_profile;
static rr_settings_t settings;
static connect_state_t link;
static dji_rs_sdk_connect_result_t first_result;
static unsigned attempts, sleeps;
static unsigned worker_ticks = 3;
static unsigned rs_init, action_init, ble_init_count, action_attempts;
static esp_err_t rs_init_result;
static TickType_t action_started[3];
static bool maintenance, manual_pair, re_pair_during_delay;
static bool live_status;
static unsigned registered_at;
bool ble_client_registered(void) { return xTaskGetTickCount() >= registered_at; }
static bool profile_present, wake_saved, wrong_type, missing, sleeping, recording_now;
static unsigned wake_count;
static unsigned subscriptions, shutters;
static bool fail_subscription, fail_radio, fail_disconnect;
unsigned dji_wake_broadcast_count(void) { return wake_count; }
static const uint8_t saved_peer[7] = {0x18,0x23,0x17,0x0a,0x01,0xfe,0};
static bool scan_error;
bool ble_reconnect_target_absent(void) { return missing && !scan_error; }
void dji_wake_retry_stop(void) {}
bool dji_wake_broadcast(const uint8_t peer[7], bool (*allowed)(void)) {
    assert(allowed() && !memcmp(peer, saved_peer, 7) && s_command_busy);
    if (fail_radio) return false;
    ++wake_count;
    return true;
}
static bool pair_on_create, pair_on_delete, fail_create;
static unsigned pair_tasks;
static jmp_buf worker_done;
static TickType_t tick;
static camera_controller_state_t gopro_state;
static bool saved_pending, last_target;
static uint8_t saved_remaining;
static unsigned record_calls;
static esp_err_t save_error, record_error, profile_error;
static camera_protocol_t selected = CAMERA_PROTOCOL_DJI_RSDK;
camera_protocol_t management_camera(void) { return selected; }
const rr_settings_t *management_settings(void) { return &settings; }
bool management_active(void) { return maintenance; }
esp_err_t management_stop_save(bool pending, uint8_t remaining) {
    if (save_error) return save_error;
    saved_pending = pending; saved_remaining = remaining; return ESP_OK;
}
esp_err_t management_stop_load(bool *pending, uint8_t *remaining) { *pending = saved_pending; *remaining = saved_remaining; return ESP_OK; }
bool management_stop_healthy(void) { return !save_error; }
TickType_t xTaskGetTickCount(void) { return tick; }
int64_t esp_timer_get_time(void) { return (int64_t)tick * 1000; }
void vTaskDelay(TickType_t ticks) {
    tick += ticks;
    if (re_pair_during_delay) {
        re_pair_during_delay = false;
        assert(camera_controller_request_pairing() == ESP_OK);
        manual_pair = true;
    }
    if (ticks == 1000 && s_selected == CAMERA_PROTOCOL_DJI_RSDK) {
        if (attempts == 1 && first_result != DJI_RSDK_CONNECT_READY) {
            assert(s_phase == (first_result == DJI_RSDK_CONNECT_REJECTED ? CAMERA_PHASE_PAIR_REJECTED :
                              first_result == DJI_RSDK_CONNECT_SUBSCRIBE_FAILED ? CAMERA_PHASE_SUBSCRIBE_FAILED :
                              CAMERA_PHASE_SCAN_FAILED));
        }
        if (++sleeps >= worker_ticks) longjmp(worker_done, 1);
    }
}
void vTaskDelete(TaskHandle_t task) {
    (void)task;
    if (pair_on_delete) {
        pair_on_delete = false;
        assert(camera_controller_request_pairing() == ESP_OK);
    }
}
BaseType_t xTaskCreate(void (*task)(void *), const char *name, unsigned stack,
                      void *argument, unsigned priority, TaskHandle_t *handle) {
    (void)name; (void)stack; (void)argument; (void)priority;
    if (task == pair_camera_task) ++pair_tasks;
    if (task == reconnect_task && pair_on_create) {
        pair_on_create = false;
        assert(camera_controller_request_pairing() == ESP_ERR_INVALID_STATE);
    }
    if (fail_create) return 0;
    if (handle) *handle = (void *)1;
    return pdPASS;
}
uint32_t esp_random(void) { return 1234; }
void ble_set_reconnect_target(const uint8_t *address, uint8_t type) { (void)address; (void)type; }
void ble_get_diagnostics(ble_diagnostics_t *d) { d->address_type = wrong_type ? 1 : 0; }
int nvs_open(const char *name, int mode, nvs_handle_t *h) { (void)name; (void)mode; *h = 1; return ESP_OK; }
int nvs_set_blob(nvs_handle_t h, const char *key, const void *value, size_t length) {
    (void)h; (void)key; (void)value; (void)length; return ESP_OK;
}
int nvs_get_blob(nvs_handle_t h, const char *key, void *value, size_t *length) {
    (void)h;
    if (!profile_present || (!strcmp(key, "wake_peer") && !wake_saved)) return ESP_FAIL;
    assert(*length == 7); memcpy(value, saved_peer, 7);
    if (!strcmp(key, "wake_peer") && wrong_type) ((uint8_t *)value)[6] = 1;
    return ESP_OK;
}
int nvs_commit(nvs_handle_t h) { (void)h; return profile_error; }
int nvs_erase_key(nvs_handle_t h, const char *key) {
    (void)h; assert(!strcmp(key, "wake_peer"));
    if (!wake_saved) return ESP_ERR_NVS_NOT_FOUND;
    wake_saved = false;
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { (void)h; }
connect_state_t connect_logic_get_state(void) { return link; }
int connect_logic_ble_init(void) { ++ble_init_count; return 0; }
int connect_logic_ble_connect(bool remembered) {
    assert(remembered == (!manual_pair || picker_pairing()));
    if (missing) { link = BLE_INIT_COMPLETE; return -1; }
    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2 && remembered) {
        assert(action_attempts < 3);
        action_started[action_attempts++] = tick;
        tick += action_attempts == 1 ? 250 : 1250;
        return -1;
    }
    link = BLE_CONNECTED; s_ble_profile.connection_status.is_connected = true; return 0;
}
int connect_logic_ble_disconnect(void) {
    if (fail_disconnect) return -1;
    link = BLE_INIT_COMPLETE; s_ble_profile.connection_status.is_connected = false; return 0;
}
esp_err_t dji_rs_sdk_init(void) { ++rs_init; return rs_init_result; }
void dji_rs_sdk_reset(void) {}
dji_rs_sdk_connect_result_t dji_rs_sdk_connect(uint16_t code, bool remembered) {
    assert(code == 1234 && remembered == !manual_pair);
    ++attempts;
    if (attempts == 1 && first_result != DJI_RSDK_CONNECT_READY) return first_result;
    link = PROTOCOL_CONNECTED; return DJI_RSDK_CONNECT_READY;
}
bool dji_rs_sdk_resubscribe(void) {
    assert(s_command_busy && !maintenance && link == PROTOCOL_CONNECTED && !live_status);
    ++subscriptions;
    return !fail_subscription;
}
int dji_rs_sdk_set_recording(bool recording) { (void)recording; ++shutters; return 0; }
void dji_rs_sdk_get_snapshot(camera_snapshot_t *snapshot) {
    *snapshot = (camera_snapshot_t){.valid = live_status, .sleeping = sleeping, .power_on = !sleeping, .recording = recording_now};
}
void dji_action2_init(dji_action2_disconnect_callback_t callback) { ++action_init; assert(callback == action2_disconnected); }
void dji_action2_load_profile(void) {}
bool dji_action2_get_profile(uint8_t address[6], uint8_t *type) {
    if (address) memset(address, 1, 6);
    if (type) *type = 0;
    return action_attempts < 3;
}
void dji_action2_reset(void) {}
void dji_action2_detach(void) {}
esp_err_t dji_action2_begin_session(void) { return ESP_OK; }
esp_err_t dji_action2_begin_selected(void) { return ESP_OK; }
bool dji_action2_confirm_selected(void) { return true; }
esp_err_t dji_action2_trigger_pairing(void) { return ESP_OK; }
esp_err_t dji_action2_set_recording(bool recording, bool auto_video) { (void)recording; (void)auto_video; return ESP_OK; }
bool dji_action2_is_ready(void) { return false; }
void dji_action2_get_state(dji_action2_state_t *state) { *state = (dji_action2_state_t){0}; }
esp_err_t gopro_init(bool auto_wake) { (void)auto_wake; return ESP_OK; }
void gopro_start(void) {}
esp_err_t gopro_request_recording(bool recording) { ++record_calls; last_target = recording; return record_error; }
esp_err_t gopro_request_hilight(void) { return ESP_OK; }
void gopro_request_pairing(void) {}
void gopro_get_state(camera_controller_state_t *state) { *state = gopro_state; }
static camera_controller_state_t nano;
static bool nano_started, nano_pairing;
esp_err_t dji_nano_init(void) { nano.protocol = CAMERA_PROTOCOL_DJI_NANO; return ESP_OK; }
void dji_nano_start(void) { nano_started = true; }
void dji_nano_request_pairing(void) { nano_pairing = true; }
esp_err_t dji_nano_request_recording(bool start) { ++record_calls; last_target = start; return ESP_OK; }
void dji_nano_get_state(camera_controller_state_t *state) { *state = nano; }

static void run_worker(dji_rs_sdk_connect_result_t failure, bool active) {
    s_selected = CAMERA_PROTOCOL_DJI_RSDK; s_rs_saved = true;
    memcpy(s_ble_profile.remote_bda, s_rs_profile, 6);
    s_initialized = true; s_command_busy = false; s_dji_worker = DJI_IDLE;
    s_phase = CAMERA_PHASE_IDLE; link = BLE_INIT_COMPLETE;
    s_ble_profile.connection_status.is_connected = false;
    attempts = sleeps = 0; first_result = failure; maintenance = active;
    if (!setjmp(worker_done)) auto_connect_task(NULL);
}
static void test_wake_worker(void)
{
    s_selected = CAMERA_PROTOCOL_DJI_RSDK;
    maintenance = false;
    s_rs_saved = false;
    tick = 0; wait_for_dji_startup(); assert(tick == 500);
    s_rs_saved = true;
    tick = 0; wait_for_dji_startup(); assert(tick == 20);
    registered_at = 201;
    tick = 0; wait_for_dji_startup(); assert(tick == 220);
    registered_at = 700;
    tick = 0; wait_for_dji_startup(); assert(tick == 500);
    registered_at = 0;
    maintenance = true;
    tick = 0; wait_for_dji_startup(); assert(tick == 500);
    maintenance = false;
    s_selected = CAMERA_PROTOCOL_DJI_ACTION2;
    tick = 0; wait_for_dji_startup(); assert(tick == 20);
    selected = CAMERA_PROTOCOL_DJI_RSDK;
    settings.link_paused = false;
    maintenance = manual_pair = false;
    missing = true;
    tick = 1000;
    assert(camera_controller_init() == ESP_OK && !s_wake_enabled); /* no target */
    profile_present = true;
    assert(camera_controller_init() == ESP_OK && !s_wake_enabled); /* no opt-in */
    pair_camera(true);
    assert(!wake_count);
    wrong_type = wake_saved = true;
    assert(camera_controller_init() == ESP_OK && !s_wake_enabled);
    wrong_type = false;
    assert(camera_controller_init() == ESP_OK && s_wake_enabled);
    scan_error = true; pair_camera(true); assert(!wake_count);
    scan_error = false;
    pair_camera(true);
    assert(wake_count == 1);
    tick = 8999; pair_camera(true); assert(wake_count == 1);
    tick = 9000; pair_camera(true); assert(wake_count == 2);
    tick = 17000; pair_camera(true); assert(wake_count == 3);
    tick = 25000; pair_camera(true); assert(wake_count == 4);
    tick = 33000; pair_camera(true); assert(wake_count == 4 && !s_wake_enabled);
    assert(s_wake_result == WAKE_TIMEOUT);
    camera_controller_cancel_wake(); assert(s_wake_result == WAKE_TIMEOUT);
    tick = 1000; fail_radio = true;
    assert(camera_controller_init() == ESP_OK);
    pair_camera(true); assert(s_wake_result == WAKE_RADIO_ERROR);
    fail_radio = false;
    tick = 1000;
    assert(camera_controller_init() == ESP_OK);
    maintenance = true;
    pair_camera(true);
    assert(!s_wake_enabled && wake_count == 4);
    maintenance = missing = false;
    memcpy(s_ble_profile.remote_bda, saved_peer, 6);
    assert(camera_controller_init() == ESP_OK);
    wrong_type = true;
    unsigned before = attempts;
    pair_camera(true);
    assert(!s_wake_enabled && attempts == before && !s_ble_profile.connection_status.is_connected);
    wrong_type = false;
    assert(camera_controller_init() == ESP_OK);
    s_ble_profile.connection_status.is_connected = true;
    live_status = false; assert(!boot_wake_allowed()); /* no fresh status */
    live_status = sleeping = true; assert(boot_wake_allowed());
    recording_now = true; assert(!boot_wake_allowed() && !s_wake_enabled);
    assert(camera_controller_init() == ESP_OK);
    sleeping = recording_now = false; assert(!boot_wake_allowed() && !s_wake_enabled);
    assert(camera_controller_init() == ESP_OK);
    camera_controller_cancel_wake();
    assert(!s_wake_enabled && wake_count == 4);
    assert(camera_controller_init() == ESP_OK);
    sleeping = true;
    run_worker(DJI_RSDK_CONNECT_READY, false);
    assert(wake_count == 5 && attempts == 1);
    sleeping = false;
    camera_controller_state_t awake;
    camera_controller_get_state(&awake);
    assert(!s_wake_enabled);
    assert(strstr(camera_controller_wake_status(), "confirmed after broadcast"));
    live_status = false; tick = 0;
    assert(camera_controller_init() == ESP_OK);
    pair_camera(true);
    tick = 30000; camera_controller_cancel_wake();
    assert(s_wake_result == WAKE_NO_STATUS);
    camera_controller_get_state(&awake);
    assert(awake.phase == CAMERA_PHASE_WAITING_STATUS && !awake.recording_valid);
    maintenance = true; recover_status(); maintenance = false;
    s_command_busy = true; recover_status(); s_command_busy = false;
    wrong_type = true; recover_status(); wrong_type = false;
    assert(!subscriptions && !s_command_busy);
    recover_status(); assert(subscriptions == 1 && s_recovery == STATUS_RETRY);
    tick += 2999; recover_status(); assert(subscriptions == 1);
    maintenance = live_status = true; recover_status();
    assert(s_recovery == STATUS_RESTORED && s_wake_result == WAKE_NO_STATUS);
    maintenance = false;
    live_status = false; tick += 5000; fail_subscription = true;
    recover_status(); assert(subscriptions == 2 && s_recovery == STATUS_SEND_FAILED);
    fail_subscription = false;
    tick += 3000; recover_status(); assert(subscriptions == 3);
    tick += 3000; recover_status(); assert(link == BLE_INIT_COMPLETE && s_recovery == STATUS_RECONNECT);
    pair_camera(true); tick += 4999; recover_status(); assert(subscriptions == 3);
    tick++; recover_status(); tick += 3000; recover_status(); tick += 3000; recover_status();
    assert(subscriptions == 5 && link == PROTOCOL_CONNECTED && s_recovery == STATUS_COOLDOWN);
    live_status = true; recover_status();
    assert(s_recovery == STATUS_RECONNECTED && !shutters && !s_command_busy && wake_count == 5);
    tick += 60000; live_status = false; fail_disconnect = true;
    recover_status(); tick += 3000; recover_status(); tick += 3000; recover_status();
    assert(subscriptions == 7 && s_recovery == STATUS_DISCONNECT_FAILED && link == PROTOCOL_CONNECTED);
    fail_disconnect = false; tick += 59999; recover_status();
    assert(link == PROTOCOL_CONNECTED && subscriptions == 7);
    tick++; recover_status(); assert(link == BLE_INIT_COMPLETE);
    pair_camera(true); live_status = true; recover_status();
    assert(s_recovery == STATUS_RECONNECTED && !shutters && !s_command_busy);
    tick = 0; wake_count = 0;
    assert(camera_controller_init() == ESP_OK);
    pair_camera(true); camera_controller_get_state(&awake);
    assert(!strcmp(camera_controller_wake_status(), "Already awake"));
    assert(camera_controller_init() == ESP_OK);
    pair_camera(true); sleeping = true; tick = 30000; camera_controller_cancel_wake();
    assert(s_wake_result == WAKE_ASLEEP);
    sleeping = false;
    /* Run the actual worker through a silent but connected session, two
     * subscription retries and the saved-peer reconnect. */
    tick = 0; worker_ticks = 13; subscriptions = 0;
    live_status = wake_saved = false;
    assert(camera_controller_init() == ESP_OK);
    run_worker(DJI_RSDK_CONNECT_READY, false);
    assert(attempts == 2 && subscriptions == 2 && !shutters && !wake_count);
    assert(link == PROTOCOL_CONNECTED && s_recovery == STATUS_RECONNECT && !s_command_busy);
    worker_ticks = 3;
    settings.link_paused = true;
    assert(camera_controller_init() == ESP_OK && !s_initialized);
    settings.link_paused = false;
    s_ble_profile.connection_status.is_connected = false;
    link = BLE_INIT_COMPLETE;
    attempts = sleeps = 0;
    memset(s_ble_profile.remote_bda, 0, 6);
    profile_present = wake_saved = live_status = false;
    rs_init = ble_init_count = tick = 0;
}
int main(void) {
    test_wake_worker();
    camera_controller_state_t state;
    rs_init_result = ESP_ERR_NO_MEM;
    assert(camera_controller_init() == ESP_ERR_NO_MEM);
    camera_controller_get_state(&state);
    assert(!s_initialized && state.phase == CAMERA_PHASE_SCAN_FAILED);
    assert(rs_init == 1 && !action_init && !ble_init_count);
    selected = CAMERA_PROTOCOL_DJI_ACTION2;
    assert(camera_controller_init() == ESP_OK);
    assert(rs_init == 1 && action_init == 1 && ble_init_count == 1);
    /* Fast failures wait for the one-second interval; slow scans add no delay. */
    start_reconnect();
    reconnect_task(NULL);
    assert(action_attempts == 3 && action_started[0] == 0 &&
           action_started[1] == 1000 && action_started[2] == 2250);
    camera_controller_short_press();
    camera_controller_get_state(&state);
    assert(state.record_result == CAMERA_RECORD_OK && !record_calls && !saved_pending);
    action_attempts = 0;
    re_pair_during_delay = true;
    start_reconnect();
    reconnect_task(NULL);
    assert(manual_pair && action_attempts == 1 && s_dji_worker == DJI_IDLE && !pair_tasks &&
           !s_command_busy && s_phase == CAMERA_PHASE_ACTION2_SESSION);
    /* A failed allocation cannot accept a handoff or erase a pending STOP. */
    assert(connect_logic_ble_disconnect() == 0);
    saved_pending = true; saved_remaining = 4;
    pair_on_create = fail_create = true;
    start_reconnect();
    assert(s_dji_worker == DJI_IDLE && !pair_tasks && saved_pending);
    assert(camera_controller_request_pairing() == ESP_ERR_NO_MEM);
    assert(s_dji_worker == DJI_IDLE && saved_pending && saved_remaining == 4);
    fail_create = false;
    pair_tasks = 0;
    /* Once the worker has released ownership, even before vTaskDelete returns,
     * a new request must launch its own task and clear command_pending. */
    assert(connect_logic_ble_disconnect() == 0);
    action_attempts = 3;
    pair_on_delete = true;
    start_reconnect();
    reconnect_task(NULL);
    assert(s_dji_worker == DJI_PAIR_QUEUED && pair_tasks == 1);
    assert(camera_controller_request_pairing() == ESP_ERR_INVALID_STATE);
    pair_camera_task(NULL);
    camera_controller_get_state(&state);
    assert(!state.command_pending && s_dji_worker == DJI_IDLE && s_phase == CAMERA_PHASE_ACTION2_SESSION);
    manual_pair = false;
    selected = CAMERA_PROTOCOL_DJI_RSDK;
    rs_init_result = ESP_OK;
    assert(camera_controller_init() == ESP_OK && rs_init == 2 && action_init == 1 && ble_init_count == 2);
    run_worker(DJI_RSDK_CONNECT_FAILED, false);
    assert(attempts == 2 && s_phase == CAMERA_PHASE_READY);
    run_worker(DJI_RSDK_CONNECT_SUBSCRIBE_FAILED, false);
    assert(attempts == 2 && s_phase == CAMERA_PHASE_READY);
    run_worker(DJI_RSDK_CONNECT_REJECTED, false);
    assert(attempts == 1 && s_phase == CAMERA_PHASE_PAIR_REJECTED);
    /* Explicit manual pairing clears rejection and uses first-pair verification. */
    manual_pair = true; pair_camera(false); manual_pair = false;
    assert(attempts == 2 && s_phase == CAMERA_PHASE_READY);
    s_ble_profile.remote_bda[0] = 42;
    wake_saved = true;
    profile_error = ESP_FAIL;
    manual_pair = true; pair_camera(false); manual_pair = false;
    camera_controller_get_state(&state);
    assert(state.profile_save_error && s_rs_profile[0] == 42 && !wake_saved);
    profile_error = ESP_OK;
    pair_camera(true);
    camera_controller_get_state(&state);
    assert(!state.profile_save_error && s_rs_profile[0] == 42);
    /* A previous READY link, a different device and a subscription without
     * live status must never confirm a targeted replacement. */
    for (unsigned i = 0; i < 4; ++i) {
        uint8_t target[6] = {88}, empty[] = {0};
        char report[256];
        assert(picker_begin(0) && picker_report(report, sizeof(report), 1) > 0);
        observe(target, 0, -40, empty, 1, 0);
        scan_end(true);
        assert(picker_choose(pick.id, 0, 2));
        live_status = i != 1;
        manual_pair = true;
        s_dji_worker = DJI_PAIR_QUEUED;
        if (i) memcpy(s_ble_profile.remote_bda, target, 6);
        else memcpy(s_ble_profile.remote_bda, s_rs_profile, 6);
        profile_error = i == 2 ? ESP_FAIL : ESP_OK;
        pair_camera_task(NULL);
        assert(pick.phase == (i < 2 ? PICK_FAILED : i == 2 ? PICK_SAVE_ERROR : PICK_SAVED));
        if (i < 2) assert(s_rs_profile[0] == 42);
    }
    manual_pair = live_status = false;
    assert(s_rs_profile[0] == 88 && !s_rs_save_error);
    run_worker(DJI_RSDK_CONNECT_FAILED, true);
    assert(!attempts); /* Maintenance inhibits background R SDK reconnect. */
    assert(camera_controller_request_hilight() == ESP_ERR_INVALID_STATE);
    maintenance = false;
    assert(camera_controller_request_hilight() == ESP_ERR_INVALID_STATE);
    s_selected = CAMERA_PROTOCOL_GOPRO;
    assert(camera_controller_request_hilight() == ESP_OK && !record_calls);
    gopro_state = (camera_controller_state_t){.protocol = CAMERA_PROTOCOL_GOPRO,
        .phase = CAMERA_PHASE_READY, .recording_valid = true, .link_connected = true};
    saved_pending = true; saved_remaining = 5; save_error = ESP_FAIL;
    gopro_state.snapshot = (camera_snapshot_t){.valid = true, .storage_valid = true, .storage = 2};
    assert(camera_controller_request_recording(true) == ESP_ERR_INVALID_STATE && !record_calls);
    assert(saved_pending && saved_remaining == 5);
    gopro_state.snapshot.storage = 0;
    assert(camera_controller_request_recording(true) == ESP_FAIL && record_calls == 0);
    assert(saved_pending && saved_remaining == 5); /* START cannot resurrect an old STOP after reboot. */
    gopro_state.recording = true;
    gopro_state.snapshot.storage = 2;
    assert(camera_controller_request_recording(false) == ESP_OK && record_calls == 1 && !last_target);
    gopro_state.snapshot = (camera_snapshot_t){0};
    camera_controller_get_state(&state);
    assert(state.stop_persistence_error); /* Storage failure must not prevent a real STOP attempt. */
    save_error = 0; record_error = ESP_FAIL;
    assert(camera_controller_request_recording(true) == ESP_FAIL && saved_pending && saved_remaining == 5);
    record_error = 0;
    uint32_t old_sequence = s_manual_sequence;
    assert(camera_controller_request_recording(true) == ESP_OK && !saved_pending);
    assert(s_manual_sequence == old_sequence + 1);
    assert(camera_controller_persist_stop(true, 5, old_sequence) == ESP_ERR_INVALID_STATE && !saved_pending);
    camera_controller_stop_status(5, false, old_sequence); assert(s_stop_countdown == 0);
    camera_controller_stop_status(0, true, old_sequence); assert(!s_stop_review);
    camera_controller_stop_status(0, true, s_manual_sequence); assert(s_stop_review);
    camera_controller_stop_status(5, false, s_manual_sequence); assert(s_stop_countdown == 5 && !s_stop_review);
    camera_controller_stop_status(0, false, 0); assert(s_stop_countdown == 0);
    unsigned previous_calls = record_calls;
    assert(camera_controller_automate_recording(false, old_sequence) == ESP_ERR_INVALID_STATE && record_calls == previous_calls);
    gopro_state.recording_valid = false;
    assert(camera_controller_request_recording(false) == ESP_ERR_INVALID_STATE && record_calls == previous_calls);
    selected = CAMERA_PROTOCOL_DJI_NANO;
    assert(camera_controller_init() == ESP_OK);
    camera_controller_start();
    assert(nano_started && camera_controller_request_hilight() == ESP_ERR_INVALID_STATE);
    nano.link_connected = true; nano.phase = CAMERA_PHASE_WAITING_STATUS;
    assert(camera_controller_request_pairing() == ESP_ERR_INVALID_STATE);
    camera_controller_short_press();
    assert(record_calls == previous_calls);
    nano.phase = CAMERA_PHASE_READY; nano.recording_valid = true;
    assert(camera_controller_automate_recording(true, s_manual_sequence) == ESP_OK && last_target);
    nano.recording = true;
    camera_controller_short_press();
    assert(record_calls == previous_calls + 2 && !last_target && saved_pending);
    old_sequence = s_manual_sequence;
    assert(camera_controller_request_pairing() == ESP_ERR_INVALID_STATE && !nano_pairing);
    assert(s_manual_sequence == old_sequence && saved_pending);
    nano.recording = false;
    assert(camera_controller_request_pairing() == ESP_OK && nano_pairing && !saved_pending);
    camera_controller_get_state(&state);
    assert(state.manual_pairing && state.manual_command_sequence != old_sequence);
    assert(camera_controller_persist_stop(true, 0, old_sequence) == ESP_ERR_INVALID_STATE && !saved_pending);
    assert(camera_controller_automate_recording(false, old_sequence) == ESP_ERR_INVALID_STATE);
    puts("Camera controller transient reconnect, subscription failure, rejection and manual recovery passed.");
    return 0;
}
