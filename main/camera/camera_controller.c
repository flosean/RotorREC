#ifdef RR_CONTROLLER_HOST_TEST
#include "camera_controller_test_platform.h"
#else
#include "camera_controller.h"
#include "gopro/gopro.h"
#include "management/management.h"
#include <stdbool.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ble.h"
#include "connect_logic.h"
#include "dji/dji_action2.h"
#include "dji/dji_rs_sdk.h"
#endif
#include <stdatomic.h>
#include "camera_picker.h"
#include "recording_feedback.h"
#include "dji/dji_nano.h"
#include "camera_telemetry.h"
#include <string.h>

static recording_feedback_t s_record_feedback;
static camera_telemetry_t s_telemetry;
static uint32_t s_feedback_generation;
static uint32_t s_manual_sequence;
static bool s_manual_target;
static bool s_manual_pairing;
static uint8_t s_stop_countdown;
static atomic_flag s_request_lock = ATOMIC_FLAG_INIT;
static portMUX_TYPE s_feedback_mux = portMUX_INITIALIZER_UNLOCKED;
static atomic_bool s_initialized;
/* One atomic handoff: a queued pair either owns a new task or takes over
 * the current Action 2 reconnect worker, never a task that already exited. */
enum { DJI_IDLE, DJI_ALLOCATING, DJI_RECONNECTING, DJI_PAIR_QUEUED };
static atomic_int s_dji_worker;
static camera_protocol_t s_selected;

static const char *TAG = "CAMERA_CONTROLLER";

static volatile camera_phase_t s_phase = CAMERA_PHASE_INITIALIZING;
static volatile camera_protocol_t s_protocol = CAMERA_PROTOCOL_NONE;
static volatile uint16_t s_pairing_code;
static atomic_bool s_command_busy;
static volatile int s_last_command_result;
static bool s_rs_saved;
static atomic_bool s_rs_save_error;
static uint8_t s_rs_profile[7];

static bool take_command(void)
{
    return !atomic_exchange(&s_command_busy, true);
}

static void set_recording_task(void *argument)
{
    bool recording = (uintptr_t)argument != 0;
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    if (state.phase != CAMERA_PHASE_READY || !state.recording_valid || state.saving) {
        s_last_command_result = -1;
    } else if (state.protocol == CAMERA_PROTOCOL_DJI_ACTION2) {
        s_last_command_result = dji_action2_set_recording(recording, management_settings()->action2_auto_video);
    } else if (state.protocol == CAMERA_PROTOCOL_DJI_RSDK) {
        s_last_command_result = dji_rs_sdk_set_recording(recording);
        if (s_last_command_result == -2 || s_last_command_result == -3)
            connect_logic_ble_disconnect();
    } else {
        s_last_command_result = -1;
    }
    ESP_LOGI(TAG, "External record target=%u result=%d", recording, s_last_command_result);
    s_command_busy = false;
    vTaskDelete(NULL);
}

static esp_err_t dispatch_recording(bool recording)
{
    if (!s_initialized || management_active()) return ESP_ERR_INVALID_STATE;
    if (s_selected == CAMERA_PROTOCOL_GOPRO) return gopro_request_recording(recording);
    if (s_selected == CAMERA_PROTOCOL_DJI_NANO) return dji_nano_request_recording(recording);
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    if (!camera_can_set_recording(&state, recording) || !take_command()) return ESP_ERR_INVALID_STATE;
    if (xTaskCreate(set_recording_task, "camera_record", 4096,
                    (void *)(uintptr_t)recording, 5, NULL) != pdPASS) {
        s_command_busy = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t recording_request(bool recording, bool manual, uint32_t sequence)
{
    if (atomic_flag_test_and_set(&s_request_lock)) return ESP_ERR_INVALID_STATE;
    if (!manual && sequence != s_manual_sequence) {
        atomic_flag_clear(&s_request_lock);
        return ESP_ERR_INVALID_STATE;
    }
    camera_controller_state_t before;
    camera_controller_get_state(&before);
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (s_initialized && !management_active() && camera_can_set_recording(&before, recording)) {
        bool old_pending = false;
        uint8_t old_remaining = 0;
        esp_err_t loaded = management_stop_load(&old_pending, &old_remaining);
        /* Replace durable intent before START so a reset cannot resurrect an old
         * STOP against a new clip. A failed save must never block an actual STOP. */
        esp_err_t saved = management_stop_save(!recording, 0);
        result = recording && saved != ESP_OK ? saved : dispatch_recording(recording);
        if (result != ESP_OK && loaded == ESP_OK) (void)management_stop_save(old_pending, old_remaining);
    }
    portENTER_CRITICAL(&s_feedback_mux);
    recording_feedback_request(&s_record_feedback, (uint32_t)(esp_timer_get_time() / 1000),
                               recording, result == ESP_OK);
    ++s_feedback_generation;
    if (manual && result == ESP_OK) {
        ++s_manual_sequence;
        s_manual_target = recording;
        s_manual_pairing = false;
        s_stop_countdown = 0;
    }
    portEXIT_CRITICAL(&s_feedback_mux);
    atomic_flag_clear(&s_request_lock);
    return result;
}

esp_err_t camera_controller_request_hilight(void)
{
    if (!s_initialized || management_active() || s_selected != CAMERA_PROTOCOL_GOPRO)
        return ESP_ERR_INVALID_STATE;
    return gopro_request_hilight();
}

esp_err_t camera_controller_request_recording(bool recording) { return recording_request(recording, true, 0); }
esp_err_t camera_controller_automate_recording(bool recording, uint32_t sequence)
{ return recording_request(recording, false, sequence); }
esp_err_t camera_controller_persist_stop(bool pending, uint8_t remaining, uint32_t sequence)
{
    if (atomic_flag_test_and_set(&s_request_lock)) return ESP_ERR_INVALID_STATE;
    /* An old bridge snapshot must not restore STOP after a newer manual START. */
    esp_err_t result = sequence == s_manual_sequence ? management_stop_save(pending, remaining) : ESP_ERR_INVALID_STATE;
    atomic_flag_clear(&s_request_lock);
    return result;
}
void camera_controller_stop_countdown(uint8_t seconds, uint32_t sequence)
{
    portENTER_CRITICAL(&s_feedback_mux);
    if (!seconds || sequence == s_manual_sequence) s_stop_countdown = seconds;
    portEXIT_CRITICAL(&s_feedback_mux);
}

static void pair_camera(bool use_saved);
static void start_reconnect(void);

static void action2_disconnected(void)
{
    s_protocol = CAMERA_PROTOCOL_DJI_ACTION2;
    s_phase = CAMERA_PHASE_RECONNECTING;
    ESP_LOGW(TAG, "Action 2 link lost; reconnecting");
    start_reconnect();
}

static void detach_action2(void)
{
    dji_action2_detach();
    if (s_ble_profile.connection_status.is_connected) {
        connect_logic_ble_disconnect();
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

static void reconnect_task(void *argument)
{
    (void)argument;
    /* A task may run before xTaskCreate returns. Only a live worker can
     * accept a handoff, never a pending allocation that could fail. */
    s_dji_worker = DJI_RECONNECTING;
    uint8_t address[ESP_BD_ADDR_LEN];
    uint8_t address_type;
    const TickType_t interval = pdMS_TO_TICKS(1000);
    TickType_t last_attempt = xTaskGetTickCount() - interval;

    while (!dji_action2_is_ready() && s_dji_worker == DJI_RECONNECTING &&
           dji_action2_get_profile(address, &address_type)) {
        s_phase = CAMERA_PHASE_RECONNECTING;
        TickType_t elapsed = xTaskGetTickCount() - last_attempt;
        if (elapsed < interval) vTaskDelay(interval - elapsed);
        if (s_dji_worker == DJI_PAIR_QUEUED) break;
        last_attempt = xTaskGetTickCount();

        if (picker_link_begin(false, NULL) == PICK_BLOCKED) continue;
        ble_set_reconnect_target(address, address_type);
        int connected = connect_logic_ble_connect(true);
        picker_link_end();
        if (connected != 0) continue;
        if (s_dji_worker == DJI_RECONNECTING && dji_action2_begin_session() == ESP_OK) {
            for (int i = 0; i < 100 && s_dji_worker == DJI_RECONNECTING && !dji_action2_is_ready() &&
                            s_ble_profile.connection_status.is_connected; ++i) {
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            if (dji_action2_is_ready()) {
                s_phase = CAMERA_PHASE_READY;
                ESP_LOGI(TAG, "Action 2 session restored");
                break;
            }
        }
        if (s_dji_worker == DJI_RECONNECTING) detach_action2();
    }

    /* Manual discovery can reuse this worker instead of allocating another stack. */
    int expected = DJI_RECONNECTING;
    if (!atomic_compare_exchange_strong(&s_dji_worker, &expected, DJI_IDLE) && expected == DJI_PAIR_QUEUED) {
        detach_action2();
        pair_camera(false);
    }
    vTaskDelete(NULL);
}

static void start_reconnect(void)
{
    int expected = DJI_IDLE;
    if (!atomic_compare_exchange_strong(&s_dji_worker, &expected, DJI_ALLOCATING)) return;
    BaseType_t created = xTaskCreate(reconnect_task, "action2_reconnect", 8192,
                                     NULL, 5, NULL);
    if (created != pdPASS) {
        s_phase = CAMERA_PHASE_SCAN_FAILED;
        s_dji_worker = DJI_IDLE;
        ESP_LOGE(TAG, "Could not start Action 2 reconnect task");
    }
}

static void pair_camera(bool use_saved)
{
    bool explicit_pair = s_dji_worker == DJI_PAIR_QUEUED;
    if (!take_command()) {
        if (explicit_pair) picker_finish(false, false);
        s_dji_worker = DJI_IDLE;
        return;
    }
    uint8_t peer[7];
    picker_link_t pick = picker_link_begin(explicit_pair, peer);
    s_dji_worker = DJI_IDLE;
    if (pick == PICK_BLOCKED) {
        if (explicit_pair) picker_finish(false, false);
        s_command_busy = false;
        return;
    }
    bool targeted = pick == PICK_SELECTED;
    s_last_command_result = 0;
    s_protocol = CAMERA_PROTOCOL_NONE;

    connect_state_t state = connect_logic_get_state();
    if (state == BLE_CONNECTED || state == PROTOCOL_CONNECTED) {
        if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2) dji_action2_detach();
        connect_logic_ble_disconnect();
        vTaskDelay(pdMS_TO_TICKS(800));
    }

    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2) dji_action2_reset();
    else dji_rs_sdk_reset();
    s_phase = CAMERA_PHASE_SCANNING;
    bool remembered = use_saved && s_selected == CAMERA_PROTOCOL_DJI_RSDK && s_rs_saved;
    if (targeted) ble_set_reconnect_target(peer, peer[6]);
    else if (remembered) ble_set_reconnect_target(s_rs_profile, s_rs_profile[6]);
    int connected = connect_logic_ble_connect(remembered || targeted);
    ble_diagnostics_t remote;
    ble_get_diagnostics(&remote);
    if (connected != 0 || !picker_matches(s_ble_profile.remote_bda, remote.address_type)) {
        s_phase = s_ble_profile.connection_status.is_connected
            ? CAMERA_PHASE_GATT_MISMATCH
            : CAMERA_PHASE_SCAN_FAILED;
        if (targeted) {
            if (s_ble_profile.connection_status.is_connected) connect_logic_ble_disconnect();
            picker_finish(false, false);
        }
        picker_link_end();
        s_command_busy = false;
        return;
    }

    if (s_selected == CAMERA_PROTOCOL_DJI_RSDK) {
        s_pairing_code = (uint16_t)(esp_random() % 10000);
        s_phase = CAMERA_PHASE_VERIFYING;
        dji_rs_sdk_connect_result_t result = dji_rs_sdk_connect(s_pairing_code, remembered);
        if (targeted && result == DJI_RSDK_CONNECT_READY) {
            /* Subscription acknowledgement alone does not prove that status is arriving. */
            camera_snapshot_t snapshot = {0};
            for (unsigned i = 0; i < 80 && connect_logic_get_state() == PROTOCOL_CONNECTED; ++i) {
                dji_rs_sdk_get_snapshot(&snapshot);
                if (snapshot.valid) break;
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            if (!snapshot.valid || connect_logic_get_state() != PROTOCOL_CONNECTED ||
                !picker_matches(s_ble_profile.remote_bda, remote.address_type))
                result = DJI_RSDK_CONNECT_SUBSCRIBE_FAILED;
        }
        s_protocol = CAMERA_PROTOCOL_DJI_RSDK;
        s_phase = result == DJI_RSDK_CONNECT_READY ? CAMERA_PHASE_READY :
                  result == DJI_RSDK_CONNECT_REJECTED ? CAMERA_PHASE_PAIR_REJECTED :
                  result == DJI_RSDK_CONNECT_SUBSCRIBE_FAILED ? CAMERA_PHASE_SUBSCRIBE_FAILED :
                  CAMERA_PHASE_SCAN_FAILED;
        if (result == DJI_RSDK_CONNECT_READY) {
            ble_diagnostics_t diagnostics;
            ble_get_diagnostics(&diagnostics);
            uint8_t profile[7];
            memcpy(profile, s_ble_profile.remote_bda, 6);
            profile[6] = diagnostics.address_type;
            if (!s_rs_saved || s_rs_save_error || memcmp(profile, s_rs_profile, sizeof(profile))) {
                nvs_handle_t handle;
                esp_err_t saved = nvs_open("dji_rsdk", NVS_READWRITE, &handle);
                if (saved == ESP_OK) {
                    saved = nvs_set_blob(handle, "target", profile, sizeof(profile));
                    if (saved == ESP_OK) saved = nvs_commit(handle);
                    nvs_close(handle);
                }
                if (saved != ESP_OK) ESP_LOGE(TAG, "Could not save R SDK camera: %s", esp_err_to_name(saved));
                /* Keep the selected target for this boot even if NVS failed.
                 * Retry the write on reconnect instead of returning to the old camera. */
                memcpy(s_rs_profile, profile, sizeof(profile));
                s_rs_saved = true;
                s_rs_save_error = saved != ESP_OK;
            }
        } else {
            connect_logic_ble_disconnect();
        }
        if (targeted) picker_finish(result == DJI_RSDK_CONNECT_READY, !s_rs_save_error);
    } else {
        s_protocol = CAMERA_PROTOCOL_DJI_ACTION2;
        s_phase = CAMERA_PHASE_ACTION2_SESSION;
        if (targeted) {
            bool verified = false;
            if (dji_action2_begin_selected() == ESP_OK) {
                for (unsigned i = 0; i < 600 && s_ble_profile.connection_status.is_connected; ++i) {
                    if (!picker_matches(s_ble_profile.remote_bda, remote.address_type)) break;
                    if (dji_action2_confirm_selected()) { verified = true; break; }
                    vTaskDelay(pdMS_TO_TICKS(100));
                }
            }
            dji_action2_state_t active;
            dji_action2_get_state(&active);
            if (!verified) {
                detach_action2();
                s_phase = CAMERA_PHASE_PAIR_REJECTED;
            }
            picker_finish(verified, !active.profile_save_error);
        } else if (dji_action2_begin_session() != ESP_OK) s_phase = CAMERA_PHASE_PAIR_REJECTED;
    }
    picker_link_end();
    s_command_busy = false;
}

static void pair_camera_task(void *argument)
{
    (void)argument;
    pair_camera(false);
    vTaskDelete(NULL);
}

static void auto_connect_task(void *argument)
{
    (void)argument;
    vTaskDelay(pdMS_TO_TICKS(500));
    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2 && dji_action2_get_profile(NULL, NULL)) {
        s_protocol = CAMERA_PROTOCOL_DJI_ACTION2;
        s_phase = CAMERA_PHASE_RECONNECTING;
        start_reconnect();
        vTaskDelete(NULL);
        return;
    }
    if (s_dji_worker == DJI_IDLE && !management_active() && (s_rs_saved || !picker_used()))
        pair_camera(s_rs_saved);
    /* The BLE callback only invalidates the link. Restore the full R SDK session
     * here, including approval, version query and status subscription. */
    while (s_selected == CAMERA_PROTOCOL_DJI_RSDK) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (s_rs_saved && !s_command_busy && s_dji_worker == DJI_IDLE && !management_active() &&
            s_phase != CAMERA_PHASE_PAIR_REJECTED &&
            connect_logic_get_state() == BLE_INIT_COMPLETE) {
            pair_camera(true);
        }
    }
    vTaskDelete(NULL);
}

static esp_err_t init_dji(void)
{
    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2) {
        s_pairing_code = 5160;
        dji_action2_init(action2_disconnected);
    } else {
        esp_err_t result = dji_rs_sdk_init();
        if (result != ESP_OK) return result;
    }
    if (connect_logic_ble_init() != 0) return ESP_FAIL;
    if (s_selected == CAMERA_PROTOCOL_DJI_ACTION2) dji_action2_load_profile();
    else {
        nvs_handle_t handle;
        if (nvs_open("dji_rsdk", NVS_READONLY, &handle) == ESP_OK) {
            size_t size = sizeof(s_rs_profile);
            s_rs_saved = nvs_get_blob(handle, "target", s_rs_profile, &size) == ESP_OK &&
                size == sizeof(s_rs_profile) && s_rs_profile[6] <= BLE_ADDR_TYPE_RANDOM;
            nvs_close(handle);
        }
    }
    return ESP_OK;
}

esp_err_t camera_controller_init(void)
{
    s_selected = management_camera();
    /* Paused links keep their saved profiles and skip BLE entirely. */
    if (management_settings()->link_paused) {
        s_initialized = false;
        return ESP_OK;
    }
    esp_err_t result;
    switch (s_selected) {
    case CAMERA_PROTOCOL_DJI_ACTION2:
    case CAMERA_PROTOCOL_DJI_RSDK: result = init_dji(); break;
    case CAMERA_PROTOCOL_DJI_NANO: result = dji_nano_init(); break;
    case CAMERA_PROTOCOL_GOPRO: result = gopro_init(management_settings()->gopro_auto_wake); break;
    default: result = ESP_ERR_INVALID_STATE; break;
    }
    s_phase = result == ESP_OK ? CAMERA_PHASE_IDLE : CAMERA_PHASE_SCAN_FAILED;
    s_initialized = result == ESP_OK;
    return result;
}

void camera_controller_start(void)
{
    if (!s_initialized) return;
    if (s_selected == CAMERA_PROTOCOL_GOPRO) { gopro_start(); return; }
    if (s_selected == CAMERA_PROTOCOL_DJI_NANO) { dji_nano_start(); return; }
    if (xTaskCreate(auto_connect_task, "dji_auto_connect", 8192, NULL, 5, NULL) != pdPASS)
        s_phase = CAMERA_PHASE_SCAN_FAILED;
}

void camera_controller_short_press(void)
{
    if (!s_initialized || management_active()) return;
    if (s_protocol == CAMERA_PROTOCOL_DJI_ACTION2) {
        dji_action2_state_t action2;
        dji_action2_get_state(&action2);
        if (action2.stage == DJI_ACTION2_SESSION_SETUP || action2.stage == DJI_ACTION2_REJECTED) {
            if (take_command()) {
                dji_action2_trigger_pairing();
                s_command_busy = false;
            }
            return;
        }
    }
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    /* A button press without a known recording state has no toggle target.
     * Do not create a phantom failed command that blocks pairing. */
    if (camera_can_request_recording(&state)) camera_controller_request_recording(!state.recording);
}

static esp_err_t request_pairing(void)
{
    if (!s_initialized || s_command_busy || s_dji_worker == DJI_PAIR_QUEUED ||
        s_dji_worker == DJI_ALLOCATING) return ESP_ERR_INVALID_STATE;
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    if (state.command_pending || ((state.link_connected || state.phase == CAMERA_PHASE_READY) &&
        (!state.recording_valid || state.recording || state.saving))) return ESP_ERR_INVALID_STATE;
    bool previous_stop;
    uint8_t remaining;
    esp_err_t loaded = management_stop_load(&previous_stop, &remaining);
    if (loaded != ESP_OK) return loaded;
    esp_err_t clear = management_stop_save(false, 0);
    if (clear != ESP_OK) return clear;
    portENTER_CRITICAL(&s_feedback_mux);
    s_record_feedback = (recording_feedback_t){0};
    ++s_feedback_generation;
    portEXIT_CRITICAL(&s_feedback_mux);
    if (s_selected == CAMERA_PROTOCOL_GOPRO) { gopro_request_pairing(); return ESP_OK; }
    if (s_selected == CAMERA_PROTOCOL_DJI_NANO) { dji_nano_request_pairing(); return ESP_OK; }
    esp_err_t result = ESP_ERR_INVALID_STATE;
    int expected = DJI_RECONNECTING;
    if (!s_command_busy && atomic_compare_exchange_strong(&s_dji_worker, &expected, DJI_PAIR_QUEUED))
        return ESP_OK;
    expected = DJI_IDLE;
    if (!s_command_busy && atomic_compare_exchange_strong(&s_dji_worker, &expected, DJI_PAIR_QUEUED)) {
        s_phase = CAMERA_PHASE_SCANNING;
        if (xTaskCreate(pair_camera_task, "dji_pair", 8192, NULL, 5, NULL) == pdPASS) return ESP_OK;
        s_phase = CAMERA_PHASE_SCAN_FAILED;
        s_dji_worker = DJI_IDLE;
        result = ESP_ERR_NO_MEM;
    }
    if (previous_stop) {
        esp_err_t restored = management_stop_save(true, remaining);
        if (restored != ESP_OK) return restored;
    }
    return result;
}

esp_err_t camera_controller_request_pairing(void)
{
    if (atomic_flag_test_and_set(&s_request_lock)) return ESP_ERR_INVALID_STATE;
    esp_err_t result = request_pairing();
    if (result == ESP_OK) {
        /* A pending STOP belongs to the previous camera. Invalidate any
         * bridge snapshot taken before pairing cleared the stored intent. */
        portENTER_CRITICAL(&s_feedback_mux);
        ++s_manual_sequence;
        s_manual_pairing = true;
        s_stop_countdown = 0;
        portEXIT_CRITICAL(&s_feedback_mux);
    }
    atomic_flag_clear(&s_request_lock);
    return result;
}

static void get_raw_state(camera_controller_state_t *state)
{
    if (management_settings()->link_paused) {
        *state = (camera_controller_state_t){.protocol = s_selected, .phase = CAMERA_PHASE_LINK_PAUSED};
        return;
    }
    if (!s_initialized) {
        *state = (camera_controller_state_t){.protocol = s_selected, .phase = s_phase};
        return;
    }
    if (s_selected == CAMERA_PROTOCOL_GOPRO) { gopro_get_state(state); return; }
    if (s_selected == CAMERA_PROTOCOL_DJI_NANO) { dji_nano_get_state(state); return; }
    *state = (camera_controller_state_t) {
        .protocol = s_protocol,
        .phase = s_phase,
        .pairing_code = s_pairing_code,
        .last_command_result = s_last_command_result,
        .command_pending = s_command_busy || s_dji_worker == DJI_PAIR_QUEUED,
        .link_connected = s_ble_profile.connection_status.is_connected,
    };

    if (state->protocol == CAMERA_PROTOCOL_DJI_ACTION2) {
        dji_action2_state_t action2;
        dji_action2_get_state(&action2);
        state->last_command_result = action2.last_command_result;
        state->recording = action2.recording;
        state->recording_valid = action2.recording_valid;
        state->saving = action2.saving;
        state->battery_valid = action2.battery_valid;
        state->snapshot = action2.snapshot;
        state->command_pending |= action2.command_pending;
        state->profile_save_error = action2.profile_save_error;
        state->rssi = action2.rssi;
        if (state->phase != CAMERA_PHASE_RECONNECTING) {
            switch (action2.stage) {
                case DJI_ACTION2_SESSION_SETUP:
                    state->phase = CAMERA_PHASE_ACTION2_SESSION;
                    break;
                case DJI_ACTION2_WAITING_APPROVAL:
                    state->phase = CAMERA_PHASE_ACTION2_PAIRING;
                    break;
                case DJI_ACTION2_READY:
                    state->phase = CAMERA_PHASE_READY;
                    break;
                case DJI_ACTION2_REJECTED:
                    state->phase = CAMERA_PHASE_PAIR_REJECTED;
                    break;
                default:
                    break;
            }
        }
    }

    connect_state_t link = connect_logic_get_state();
    if (state->protocol == CAMERA_PROTOCOL_DJI_RSDK) {
        state->profile_save_error = s_rs_save_error;
        dji_rs_sdk_get_snapshot(&state->snapshot);
        state->recording = state->snapshot.recording;
        state->recording_valid = state->snapshot.recording_valid && link == PROTOCOL_CONNECTED;
        state->battery_valid = state->snapshot.valid && state->snapshot.battery <= 100;
        if (link != PROTOCOL_CONNECTED && state->phase == CAMERA_PHASE_READY) {
            state->phase = CAMERA_PHASE_WAITING_STATUS;
        }
    }
    if (state->phase == CAMERA_PHASE_IDLE) {
        if (link == BLE_NOT_INIT) {
            state->phase = CAMERA_PHASE_INITIALIZING;
        } else if (link == BLE_SEARCHING) {
            state->phase = CAMERA_PHASE_SCANNING;
        }
    }
}

void camera_controller_get_state(camera_controller_state_t *state)
{
    if (!state) return;
    portENTER_CRITICAL(&s_feedback_mux);
    uint32_t generation = s_feedback_generation;
    portEXIT_CRITICAL(&s_feedback_mux);
    get_raw_state(state);
    portENTER_CRITICAL(&s_feedback_mux);
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    camera_telemetry_apply(&s_telemetry, now, management_settings(), state);
    /* A snapshot taken before a new request cannot confirm that request. */
    if (generation == s_feedback_generation)
        recording_feedback_apply(&s_record_feedback, now, state);
    else
        state->record_result = s_record_feedback.result;
    state->manual_command_sequence = s_manual_sequence;
    state->manual_record_target = s_manual_target;
    state->manual_pairing = s_manual_pairing;
    state->stop_delay_remaining = s_stop_countdown;
    state->stop_persistence_error = !management_stop_healthy();
    portEXIT_CRITICAL(&s_feedback_mux);
}
