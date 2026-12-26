#include "management.h"
#include "camera_picker.h"
#include "dji_wake.h"
#include "reset.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#ifndef RR_HOST_TEST
#include "camera/camera_controller.h"
#include "ground_wifi.h"
#include "driver/uart.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#endif

static atomic_bool s_active;
static atomic_bool s_serviced;
static bool s_reset_control;
static camera_protocol_t s_camera = CAMERA_PROTOCOL_DJI_ACTION2;
static rr_settings_t s_settings, s_saved_settings;
static rr_osd_layout_t s_layout, s_saved_layout;
static atomic_bool s_resume_requested;
static esp_err_t s_storage;
static uint32_t s_uart_direction, s_saved_uart_direction;
uint32_t management_uart_direction(void) { return s_uart_direction; }
static atomic_int s_stop_storage;
static uint64_t s_stop_saved;
static bool s_stop_loaded;
static atomic_flag s_stop_lock = ATOMIC_FLAG_INIT;
static rr_parser_t s_parser;
static rr_packet_t s_request, s_last, s_reply;
static uint8_t s_wire[RR_FRAME_MAX];
static uint32_t s_session, s_sequence;
static int64_t s_activity, s_byte_time;
static esp_ota_handle_t s_ota;
static const esp_partition_t *s_partition;
static uint32_t s_size, s_offset;
static uint8_t s_sha[32];
static char s_version[32];
static mbedtls_sha256_context s_hash;
static bool s_updating, s_committed;
static bool camera_busy(void);
static atomic_bool s_wifi_requested;
/* One coherent sample: 0 unseen, bit 0 unsafe, remaining bits (time_us + 1). */
static atomic_int_fast64_t s_fc_sample;
static atomic_int_fast64_t s_restart_at;
static void (*s_reply_writer)(const uint8_t *, size_t);

/* Only the bridge task changes the pin route, never during management.
 * Do not carry a partial management request across physical input pins. */
static int uart_tx = -1, uart_rx = -1;
static bool uart_swapped, uart_msp;
void management_observe_uart(int tx, int rx, bool swapped, bool msp)
{
    if (management_active()) return;
    if (!msp) s_parser.used = 0;
    uart_tx = tx;
    uart_rx = rx;
    uart_swapped = swapped;
    uart_msp = msp;
}

/* Same owner as telemetry(). Keep history out of the ground safety decision
 * and out of flash. A Wi-Fi boot starts with no flight observations. */
static struct {
    int64_t fc, request, camera, ack, issue;
    int64_t sample, stop, blocked, confirmed, retry;
    const char *wait, *stop_result, *last_block, *active_block;
    bool stop_open, failed_start;
    const char *input, *pending, *camera_state, *last_issue, *active_issue, *osd;
    int8_t armed, user, target;
    uint16_t issue_warnings;
} history;

/* Keep the reason aligned with camera_can_set_recording. Advisory warnings
 * such as low battery must not become a reason for refusing a start. */
static const char *start_obstacle(const camera_controller_state_t *c)
{
    if (c->phase != CAMERA_PHASE_READY) return "Waiting for the camera connection and status";
    if (c->saving) return "Camera busy or saving";
    if (c->command_pending || c->snapshot.starting || c->record_result == CAMERA_RECORD_STARTING)
        return "Waiting for camera confirmation";
    uint16_t storage = c->warnings & CAMERA_STORAGE_WARNINGS;
    if (c->snapshot.valid) storage |= camera_storage_warnings(c->protocol, &c->snapshot);
    if (storage) return camera_warning_message(storage);
    if (c->snapshot.valid && c->snapshot.sleeping) return "Wake the camera";
    if (c->snapshot.valid && c->snapshot.pre_recording) return "Exit pre-recording";
    if (c->snapshot.valid && c->snapshot.temperature_valid && c->snapshot.temperature >= 2)
        return "Camera too hot";
    if (c->warnings & CAMERA_WARN_MODE) return "Select video mode";
    if (!c->recording_valid) return "Waiting for a valid recording state";
    return NULL;
}

static void note_block(const char *reason, int64_t now)
{
    if (reason && (!history.active_block || strcmp(history.active_block, reason))) {
        history.last_block = reason;
        history.blocked = now;
    }
    history.active_block = reason;
}

static void observe_camera(const camera_controller_state_t *c, int64_t now)
{
    bool settled = c->phase == CAMERA_PHASE_READY && c->recording_valid &&
        !c->saving && !c->command_pending && !c->snapshot.starting;
    if (settled && c->recording) history.confirmed = now;
    if (history.stop_open) {
        if (settled && !c->recording && c->record_result == CAMERA_RECORD_OK) {
            history.stop_result = "Standby confirmed";
            history.stop_open = false;
        } else if (c->record_result == CAMERA_RECORD_STOP_FAILED) {
            history.stop_result = "Stop failed";
        } else if (c->record_result == CAMERA_RECORD_UNKNOWN) {
            history.stop_result = "Recording state unknown";
        }
    }
    if (c->record_result == CAMERA_RECORD_START_FAILED && !history.failed_start) {
        const char *why = start_obstacle(c);
        if (!history.active_block) note_block(why ? why : "Start failed without a specific camera reason", now);
    }
    history.failed_start = c->record_result == CAMERA_RECORD_START_FAILED;
    if (c->phase == CAMERA_PHASE_READY && (c->recording_valid || c->saving || c->snapshot.starting)) {
        history.camera = now;
        history.camera_state = c->saving ? "saving" : c->snapshot.starting ? "starting" :
                               c->recording ? "recording" : "standby";
    }
    const char *issue = NULL;
    if (c->record_result >= CAMERA_RECORD_START_FAILED) issue = camera_record_message(c->record_result);
    else if (c->stop_persistence_error) issue = "!STOP NOT SAVED";
    else if (c->profile_save_error) issue = "profile_save_failed";
    else if (c->phase == CAMERA_PHASE_SCAN_FAILED) issue = "scan_failed";
    else if (c->phase == CAMERA_PHASE_GATT_MISMATCH) issue = "unsupported_services";
    else if (c->phase == CAMERA_PHASE_PAIR_REJECTED) issue = "pair_rejected";
    else if (c->phase == CAMERA_PHASE_SUBSCRIBE_FAILED) issue = "subscribe_failed";
    if (issue && (!history.active_issue || strcmp(issue, history.active_issue))) {
        history.issue = now;
        history.last_issue = issue;
        history.issue_warnings = c->warnings;
    }
    history.active_issue = issue;
}

void management_observe_control(rr_control_sample_t sample, const camera_controller_state_t *camera)
{
    if (management_active()) return;
    int64_t now = esp_timer_get_time() + 1;
    observe_camera(camera, now);
    history.sample = now;
    const char *obstacle = start_obstacle(camera);
    if (sample.request == 0) {
        history.stop = now;
        history.stop_open = !sample.refused;
        history.stop_result = sample.refused ? "Request refused" : "Awaiting standby";
    } else if (sample.request == 1) {
        if (history.stop_open) {
            history.stop_result = "Unconfirmed before next start";
            history.stop_open = false;
        }
        if (sample.start_retry) history.retry = now;
    }
    bool wants_start = sample.pending_start || (sample.button_blocked && !camera->recording);
    if (sample.request == 1 && sample.refused)
        note_block("Start request refused by module", now);
    else if (camera->record_result != CAMERA_RECORD_START_FAILED) {
        bool waiting = camera->command_pending || camera->snapshot.starting ||
            camera->record_result == CAMERA_RECORD_STARTING;
        note_block(sample.received && sample.mapped && !sample.failsafe && !s_settings.link_paused &&
                   wants_start && (!waiting || sample.button_blocked) ? obstacle : NULL, now);
    }
    /* Passthrough itself interrupts MSP. Preserve the last actual response. */
    if (sample.received) {
        history.fc = now;
        history.input = s_settings.link_paused ? "paused" : sample.failsafe ? "failsafe" :
            s_settings.record_mode == RR_RECORD_OFF ? "off" : !sample.mapped ? "unmapped" :
            sample.waiting_low ? "waiting_low" : "valid";
        history.user = sample.user;
        history.armed = sample.armed;
    }
    if (sample.request >= 0) {
        history.request = now;
        history.target = sample.request;
    }
    history.pending = camera->stop_review ? "review" :
                      sample.countdown ? "countdown" : sample.pending_stop ? "stop" :
                      sample.pending_start ? "start" : "none";
    history.wait = s_settings.link_paused ? "Link Pause is on. Connect the phone to the camera" :
        !sample.received ? "Waiting for a Betaflight status reply" :
        sample.failsafe ? "Failsafe active. Check receiver link" :
        s_settings.record_mode == RR_RECORD_OFF ? "Recording control is off" :
        !sample.mapped ? "Check Betaflight mode assignments" :
        camera->stop_review && camera->recording_valid && camera->recording ? "Previous stop unconfirmed. Check the camera" :
        sample.countdown ? "Stop delay running" :
        sample.refused ? "Command refused. Check camera status" :
        sample.request >= 0 ? "Waiting for camera confirmation" :
        sample.pending_stop ? "Waiting for confirmed standby" :
        sample.waiting_low && !sample.pending_start ? "Hold the USER switch low for 200 ms" :
        camera->recording_valid && camera->recording && !camera->saving ? "Camera reports recording" :
        obstacle ? obstacle :
        sample.manual_override ? "Manual stop overrides automatic start" :
        sample.pending_start ? "Start pending. Waiting for control or retry" :
        "No recording request pending";
}

void management_observe_osd(bool acknowledged, bool rejected)
{
    if (management_active()) return;
    history.osd = rejected ? "rejected" : acknowledged ? "ack" : "no_ack";
    if (acknowledged) history.ack = esp_timer_get_time() + 1;
    if (rejected) {
        history.issue = esp_timer_get_time() + 1;
        history.last_issue = "osd_rejected";
        history.issue_warnings = 0;
    }
}

void management_fc_state(bool valid, bool armed, bool failsafe)
{
    if (!valid) {
        int_fast64_t unseen = 0;
        atomic_compare_exchange_strong(&s_fc_sample, &unseen, 1);
        return; /* Never clear a known armed state on missing/invalid input. */
    }
    atomic_store(&s_fc_sample, (esp_timer_get_time() + 1) * 2 + (armed || failsafe));
}
bool management_ground_allowed(void)
{
    int_fast64_t sample = atomic_load(&s_fc_sample);
    return ground_wifi_active() || !sample ||
        (!(sample & 1) && esp_timer_get_time() - (sample / 2 - 1) < 5000000);
}
void management_set_reply_writer(void (*writer)(const uint8_t *, size_t)) { s_reply_writer = writer; }
void management_schedule_restart(void)
{
    int_fast64_t expected = 0;
    atomic_compare_exchange_strong(&s_restart_at, &expected, esp_timer_get_time() + 1000000);
}
void management_button_wifi(void)
{
    if (!management_active() && management_ground_allowed() && !camera_busy()) atomic_store(&s_wifi_requested, true);
}
esp_err_t management_leave_wifi(void)
{
    if (!ground_wifi_active() || s_updating || s_committed) return ESP_ERR_INVALID_STATE;
    esp_err_t result = ground_wifi_request(false);
    if (result == ESP_OK) {
        atomic_store(&s_active, false);
        management_schedule_restart();
    }
    return result;
}

static bool valid_camera(uint32_t id)
{
    return id >= CAMERA_PROTOCOL_DJI_RSDK && id <= CAMERA_PROTOCOL_DJI_NANO;
}

esp_err_t management_init(void)
{
    memset(&history, 0, sizeof(history));
    uart_tx = uart_rx = -1;
    uart_swapped = uart_msp = false;
    s_stop_loaded = false;
    s_stop_storage = ESP_OK;
    s_settings = rr_settings_defaults(CONFIG_BF_CAM_USER_MODE_ID);
    s_saved_settings = s_settings;
    s_layout = s_saved_layout = (rr_osd_layout_t){.version = 1};
    s_storage = nvs_flash_init();
    if (s_storage != ESP_OK) return s_storage;
    s_storage = rr_reset_apply(CONFIG_BF_CAM_USER_MODE_ID);
    if (s_storage != ESP_OK) return s_storage;
    s_camera = CAMERA_PROTOCOL_DJI_ACTION2;
    s_uart_direction = s_saved_uart_direction = RR_UART_AUTO;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("rotorrec", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return s_storage = err;
    uint32_t setting = 0;
    err = nvs_get_u32(handle, "uart_dir", &setting);
    if (err == ESP_OK && setting <= RR_UART_REVERSED)
        s_uart_direction = s_saved_uart_direction = setting;
    else if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(handle);
        return s_storage = err;
    }
    err = nvs_get_u32(handle, "camera_v1", &setting);
    if (err == ESP_OK && valid_camera(setting))
        s_camera = (camera_protocol_t)setting;
    else if (err != ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(handle);
        return s_storage = err == ESP_OK ? ESP_ERR_INVALID_STATE : err;
    }
    uint64_t combined = 0;
    err = nvs_get_u64(handle, "settings_v2", &combined);
    if (err == ESP_OK) {
        if (!rr_settings_decode((uint32_t)combined, &s_settings) ||
            !rr_control_decode((uint32_t)(combined >> 32), &s_settings)) err = ESP_ERR_INVALID_STATE;
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = nvs_get_u32(handle, "settings_v1", &setting);
        if (err == ESP_OK && !rr_settings_decode(setting, &s_settings)) err = ESP_ERR_INVALID_STATE;
        else if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    }
    if (err == ESP_OK) {
        size_t size = sizeof(s_layout);
        err = nvs_get_blob(handle, "osd_v1", &s_layout, &size);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        else if (err == ESP_OK && (size != sizeof(s_layout) || !rr_osd_layout_valid(&s_layout))) err = ESP_ERR_INVALID_STATE;
    }
    nvs_close(handle);
    if (err != ESP_OK) return s_storage = err;
    s_saved_settings = s_settings;
    s_saved_layout = s_layout;
    bool pending;
    uint8_t remaining;
    (void)management_stop_load(&pending, &remaining);
    return ESP_OK;
}
camera_protocol_t management_camera(void) { return s_camera; }
const rr_settings_t *management_settings(void) { return &s_settings; }
const rr_osd_layout_t *management_osd_layout(void) { return &s_layout; }
static esp_err_t stop_result(esp_err_t result)
{
    atomic_store(&s_stop_storage, result);
    return result;
}
static esp_err_t stop_load(bool *pending, uint8_t *remaining)
{
    if (s_storage != ESP_OK) return stop_result(s_storage);
    nvs_handle_t handle;
    esp_err_t err = nvs_open("rotorrec", NVS_READONLY, &handle);
    uint64_t raw = 0;
    if (err == ESP_OK) {
        err = nvs_get_u64(handle, "stop_v1", &raw);
        nvs_close(handle);
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    if (err != ESP_OK) return stop_result(err);
    s_stop_loaded = true; s_stop_saved = raw;
    /* Validate the whole camera byte so unknown IDs cannot alias a legacy STOP. */
    uint8_t camera_id = (uint8_t)(raw >> 16);
    if (raw && (((uint32_t)raw & 0xff00ffc0U) != 0x01000000U || !valid_camera(camera_id)))
        return stop_result(ESP_ERR_INVALID_STATE);
    if (raw && (raw & 63) > 30) return stop_result(ESP_ERR_INVALID_STATE);
    if (raw && (uint32_t)(raw >> 32) == rr_control_encode(&s_settings) &&
        camera_id == s_camera && s_settings.record_mode != RR_RECORD_OFF) {
        *pending = true; *remaining = (uint8_t)(raw & 63);
    }
    /* Reading the old durable value does not repair a failed intent write.
     * Keep its warning until a subsequent save succeeds (or a fresh boot). */
    return ESP_OK;
}
static esp_err_t stop_save(bool pending, uint8_t remaining)
{
    if (s_storage != ESP_OK) return stop_result(s_storage);
    if (remaining > 30) return stop_result(ESP_ERR_INVALID_ARG);
    uint64_t raw = pending ? ((uint64_t)rr_control_encode(&s_settings) << 32) |
        0x01000000U | ((uint32_t)s_camera << 16) | remaining : 0;
    if (s_stop_loaded && s_stop_saved == raw && s_stop_storage == ESP_OK) return ESP_OK;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("rotorrec", NVS_READWRITE, &handle);
    if (err != ESP_OK) return stop_result(err);
    err = nvs_set_u64(handle, "stop_v1", raw);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err == ESP_OK) { s_stop_saved = raw; s_stop_loaded = true; }
    return stop_result(err);
}
esp_err_t management_stop_load(bool *pending, uint8_t *remaining)
{
    *pending = false; *remaining = 0;
    if (atomic_flag_test_and_set(&s_stop_lock)) return ESP_ERR_INVALID_STATE;
    esp_err_t err = stop_load(pending, remaining);
    atomic_flag_clear(&s_stop_lock);
    return err;
}
esp_err_t management_stop_save(bool pending, uint8_t remaining)
{
    if (atomic_flag_test_and_set(&s_stop_lock)) return ESP_ERR_INVALID_STATE;
    esp_err_t err = stop_save(pending, remaining);
    atomic_flag_clear(&s_stop_lock);
    return err;
}
bool management_active(void) { return atomic_load(&s_active); }
bool management_stop_healthy(void) { return atomic_load(&s_stop_storage) == ESP_OK; }
bool management_healthy(void) { return atomic_load(&s_serviced); }
bool management_take_control_reset(void)
{
    bool reset = s_reset_control;
    s_reset_control = false;
    return reset;
}
void management_button_pair(void)
{
    if (management_active() || !management_ground_allowed()) return;
    if (s_settings.link_paused) atomic_store(&s_resume_requested, true);
    else if (!camera_busy() && !picker_busy()) camera_controller_request_pairing();
}
static void abort_update(void)
{
    if (s_updating) {
        esp_ota_abort(s_ota);
        mbedtls_sha256_free(&s_hash);
        s_updating = false;
    }
}
static bool blocks_maintenance(const camera_controller_state_t *state)
{
    /* Unknown status is not permission to disrupt a connected camera. */
    bool connected = state->link_connected || state->phase == CAMERA_PHASE_READY;
    return state->command_pending || (connected && (state->recording || state->saving ||
        state->phase != CAMERA_PHASE_READY || !state->recording_valid)) ||
        state->record_result == CAMERA_RECORD_UNKNOWN || state->record_result == CAMERA_RECORD_STOP_FAILED;
}
static bool camera_busy(void)
{
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    return blocks_maintenance(&state);
}
static esp_err_t save_settings(rr_settings_t candidate)
{
    if (s_storage != ESP_OK || s_updating || s_committed || camera_busy()) return ESP_ERR_INVALID_STATE;
    /* Preserve ownership across repeated saves before a restart. */
    candidate.owns_extra_lines |= s_saved_settings.owns_extra_lines;
    if (!rr_settings_valid(&candidate)) return ESP_ERR_INVALID_ARG;
    nvs_handle_t handle;
    esp_err_t err = nvs_open("rotorrec", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    /* One NVS value prevents a power cut from mixing layout and control versions. */
    uint64_t combined = rr_settings_encode(&candidate) | ((uint64_t)rr_control_encode(&candidate) << 32);
    err = nvs_set_u64(handle, "settings_v2", combined);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err == ESP_OK) s_saved_settings = candidate;
    return err;
}
static esp_err_t json_reply(int n)
{
    if (n <= 0 || n >= RR_PAYLOAD_MAX - 4) return ESP_ERR_INVALID_SIZE;
    s_reply.length = (uint16_t)(n + 4);
    return ESP_OK;
}

/* Store consent beside the camera, not in the shared recording settings.
 * The packet must name the same peer the user saw, including address type. */
static esp_err_t wake_profile(uint8_t peer[7], bool *enabled, const rr_packet_t *write)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open("dji_rsdk", write ? NVS_READWRITE : NVS_READONLY, &h);
    if (err != ESP_OK) return err;
    size_t size = 7;
    err = nvs_get_blob(h, "target", peer, &size);
    if (err == ESP_OK && (size != 7 || !dji_wake_peer_valid(peer))) err = ESP_ERR_INVALID_STATE;
    if (err == ESP_OK && write) {
        if (memcmp(peer, write->payload + 1, 7)) err = ESP_ERR_INVALID_STATE;
        else {
            const uint8_t off[7] = {0};
            err = nvs_set_blob(h, "wake_peer", write->payload[0] ? peer : off, 7);
            if (err == ESP_OK) err = nvs_commit(h);
        }
    } else if (err == ESP_OK) {
        uint8_t saved[7];
        size = sizeof(saved);
        err = nvs_get_blob(h, "wake_peer", saved, &size);
        *enabled = err == ESP_OK && size == sizeof(saved) && !memcmp(saved, peer, 7);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    }
    nvs_close(h);
    return err;
}

static esp_err_t info(void)
{
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    const esp_app_desc_t *app = esp_app_get_description();
    char elf_sha[65];
    const volatile uint8_t *elf_bytes = app->app_elf_sha256; // Filled by esptool after linking.
    for (unsigned i = 0; i < 32; ++i) snprintf(elf_sha + i * 2, 3, "%02x", elf_bytes[i]);
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    esp_ota_img_states_t status = ESP_OTA_IMG_UNDEFINED;
    esp_ota_get_state_partition(esp_ota_get_running_partition(), &status);
    char wake_peer[15] = {0};
    uint8_t peer[7];
    bool wake = false;
    if (s_camera == CAMERA_PROTOCOL_DJI_RSDK && !state.profile_save_error &&
        wake_profile(peer, &wake, NULL) == ESP_OK) {
        for (unsigned i = 0; i < 7; ++i) snprintf(wake_peer + 2*i, 3, "%02X", peer[i]);
    }
    int n = snprintf((char *)s_reply.payload + 4, RR_PAYLOAD_MAX - 4,
        "{\"product\":\"RotorREC\",\"board\":\"%.31s\",\"version\":\"%.31s\","
        "\"protocol\":1,\"layout\":1,\"capacity\":%lu,\"camera\":%u,"
        "\"phase\":%u,\"pairing_code\":%u,\"recording\":%u,\"recording_valid\":%u,\"command_pending\":%u,"
        "\"saving\":%u,\"record_result\":%u,\"battery\":%u,\"battery_valid\":%u,\"storage_error\":%d,"
        "\"pending_verify\":%u,\"updating\":%u,\"offset\":%lu,\"elf_sha256\":\"%s\","
        "\"settings_raw\":%lu,\"saved_settings_raw\":%lu,\"user_mode_id\":%u,\"osd_lines\":%u,"
        "\"osd_owned_lines\":%u,\"led_percent\":%u,\"low_battery_percent\":%u,\"link_paused\":%u,"
        "\"control_raw\":%lu,\"saved_control_raw\":%lu,\"stop_delay_remaining\":%u,\"stop_storage_error\":%d,"
        "\"telemetry_version\":1,\"gopro_controls\":1,\"action2_controls\":1,\"nano_capable\":1,\"osd_layout_version\":1,"
        "\"wifi_capable\":1,\"wifi_active\":%u,\"reset_capable\":1,\"reset_pending\":%lu,"
        "\"diag_v\":1,\"profile_save_error\":%u,\"camera_busy\":%u,\"dji_wake\":%u,\"wake_peer\":\"%s\"}",
        app->project_name, app->version, (unsigned long)(next ? next->size : 0),
        (unsigned)s_camera, (unsigned)state.phase, state.pairing_code,
        state.recording, state.recording_valid, state.command_pending, state.saving,
        (unsigned)state.record_result, state.snapshot.battery,
        state.battery_valid, s_storage, status == ESP_OTA_IMG_PENDING_VERIFY,
        s_updating, (unsigned long)s_offset, elf_sha,
        (unsigned long)rr_settings_encode(&s_settings), (unsigned long)rr_settings_encode(&s_saved_settings),
        s_settings.user_mode_id, s_settings.osd_lines, s_settings.owns_extra_lines ? 4 : 2,
        s_settings.led_percent, s_settings.low_battery_percent, s_settings.link_paused,
        (unsigned long)rr_control_encode(&s_settings), (unsigned long)rr_control_encode(&s_saved_settings),
        state.stop_delay_remaining, s_stop_storage, ground_wifi_active(), (unsigned long)rr_reset_pending(),
        state.profile_save_error, blocks_maintenance(&state), (unsigned)wake, wake_peer);
    return json_reply(n);
}
static const char *json_number(char text[21], bool valid, int64_t value)
{
    if (!valid) return "null";
    snprintf(text, 21, "%lld", (long long)value);
    return text;
}
static void json_label(char out[41], const char input[21])
{
    unsigned n = 0;
    for (unsigned i = 0; i < 20 && input[i]; ++i) {
        unsigned char c = (unsigned char)input[i];
        if (c == '"' || c == '\\') out[n++] = '\\';
        out[n++] = c >= 32 && c <= 126 ? (char)c : '?';
    }
    out[n] = 0;
}
static esp_err_t telemetry(void)
{
    camera_controller_state_t state;
    camera_controller_get_state(&state);
    const camera_snapshot_t *v = &state.snapshot;
    bool valid = state.phase == CAMERA_PHASE_READY && v->valid;
    char numbers[13][21], parameters[41], mode[41];
    json_label(parameters, v->parameters_valid && valid ? v->parameters : "");
    json_label(mode, v->mode_valid && valid ? v->mode : "");
    int n = snprintf((char *)s_reply.payload + 4, RR_PAYLOAD_MAX - 4,
        "{\"warnings\":%u,\"record_time\":%s,\"record_time_estimated\":%u,\"remain_time\":%s,"
        "\"remain_capacity\":%s,\"storage\":%s,\"temperature\":%s,\"cold\":%s,\"write_speed_error\":%s,"
        "\"parameters\":\"%s\",\"mode\":\"%s\",\"preset\":%s,\"hilights\":%s,\"eis\":\"%.4s\","
        "\"total_capacity\":%s,\"battery_mv\":%s,\"battery_temp_c10\":%s,\"battery_ma\":%s,\"starting\":%u,", state.warnings,
        json_number(numbers[0], valid && v->record_time_valid, v->record_time),
        valid && v->record_time_valid && v->record_time_estimated,
        json_number(numbers[1], valid && v->remain_time_valid, v->remain_time),
        json_number(numbers[2], valid && v->remain_capacity_valid, v->remain_capacity),
        json_number(numbers[3], valid && v->storage_valid, v->storage),
        json_number(numbers[4], valid && v->temperature_valid, v->temperature),
        json_number(numbers[5], valid && v->cold_valid, v->cold),
        json_number(numbers[6], valid && v->write_speed_valid, v->write_speed_error), parameters, mode,
        json_number(numbers[7], valid && v->preset_valid, v->preset),
        json_number(numbers[8], valid && v->hilights_valid, v->hilights), valid ? v->eis : "",
        json_number(numbers[9], valid && v->total_capacity_valid, v->total_capacity),
        json_number(numbers[10], valid && v->battery_mv_valid, v->battery_mv),
        json_number(numbers[11], valid && v->battery_temp_valid, v->battery_temp_c10),
        json_number(numbers[12], valid && v->battery_ma_valid, v->battery_ma), valid && v->starting);
    if (n <= 0 || n >= RR_PAYLOAD_MAX - 4) return ESP_ERR_INVALID_SIZE;
    int64_t now = esp_timer_get_time() + 1;
    observe_camera(&state, now);
    /* Ages are relative to this read. Only fixed firmware labels are serialized. */
    int extra = snprintf((char *)s_reply.payload + 4 + n, RR_PAYLOAD_MAX - 4 - n,
        "\"picker_version\":1,\"storage_block\":%u,\"history\":{\"uart_tx\":%d,\"uart_rx\":%d,\"swapped\":%u,\"msp\":%u,"
        "\"input\":\"%s\",\"fc_age_s\":%s,\"armed\":%d,\"user\":%d,"
        "\"request\":%d,\"request_age_s\":%s,\"pending\":\"%s\",\"camera\":\"%s\","
        "\"camera_age_s\":%s,\"osd\":\"%s\",\"ack_age_s\":%s,\"issue\":\"%s\",\"issue_age_s\":%s,\"issue_warning\":\"%s\"}}",
        (unsigned)(valid && camera_storage_warnings(state.protocol, v)),
        uart_tx, uart_rx, (unsigned)uart_swapped, (unsigned)uart_msp,
        history.input ? history.input : "", json_number(numbers[0], history.fc, (now - history.fc) / 1000000),
        history.fc ? history.armed : -1, history.fc ? history.user : -1,
        history.request ? history.target : -1, json_number(numbers[1], history.request, (now - history.request) / 1000000),
        history.pending ? history.pending : "none", history.camera_state ? history.camera_state : "",
        json_number(numbers[2], history.camera, (now - history.camera) / 1000000), history.osd ? history.osd : "",
        json_number(numbers[3], history.ack, (now - history.ack) / 1000000), history.last_issue ? history.last_issue : "",
        json_number(numbers[4], history.issue, (now - history.issue) / 1000000),
        camera_warning_message(history.issue_warnings));
    return extra > 0 ? json_reply(n + extra) : ESP_ERR_INVALID_SIZE;
}
/* Keep detailed observations in a separate optional response. Existing
 * telemetry already approaches the frame limit with full camera labels. */
static esp_err_t diagnostics(void)
{
    camera_controller_state_t c;
    camera_controller_get_state(&c);
    int64_t now = esp_timer_get_time() + 1;
    observe_camera(&c, now);
    char age[5][21], nano[160] = {0};
    if (c.protocol == CAMERA_PROTOCOL_DJI_NANO && c.phase == CAMERA_PHASE_READY && c.snapshot.valid) {
        const uint8_t *b = c.snapshot.nano_time_bytes;
        char remaining[21], elapsed[21];
        snprintf(nano, sizeof(nano),
            ",\"nano_0280\":{\"at_17\":\"%02X%02X%02X%02X\",\"at_29\":\"%02X%02X%02X%02X\","
            "\"remaining_s\":%s,\"elapsed_s\":%s,\"saving\":%u,\"recording\":%u}",
            b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7],
            json_number(remaining, c.snapshot.remain_time_valid, c.snapshot.remain_time),
            json_number(elapsed, c.snapshot.record_time_valid, c.snapshot.record_time), c.saving,c.recording);
    }
    const char *wait = ground_wifi_active() ? "Wi-Fi setup. No flight data this boot" :
        s_settings.link_paused ? "Link Pause is on. Connect the phone to the camera" :
        history.wait ? history.wait : "No flight controller status observed this boot";
    int n = snprintf((char *)s_reply.payload + 4, RR_PAYLOAD_MAX - 4,
        "{\"wait\":\"%s\",\"sample_age_s\":%s,\"stop\":\"%s\",\"stop_age_s\":%s,"
        "\"blocked\":\"%s\",\"blocked_age_s\":%s,\"rec_age_s\":%s,\"retry_age_s\":%s,"
        "\"uart_direction\":%u,\"saved_uart_direction\":%u,"
        "\"wake_broadcasts\":%u,\"wake_result\":\"%s\",\"status_recovery\":\"%s\"%s}",
        wait, json_number(age[0], history.sample, (now-history.sample)/1000000),
        history.stop_result ? history.stop_result : "", json_number(age[1], history.stop, (now-history.stop)/1000000),
        history.last_block ? history.last_block : "", json_number(age[2], history.blocked, (now-history.blocked)/1000000),
        json_number(age[3], history.confirmed, (now-history.confirmed)/1000000),
        json_number(age[4], history.retry, (now-history.retry)/1000000),
        (unsigned)s_uart_direction, (unsigned)s_saved_uart_direction,
        dji_wake_broadcast_count(), camera_controller_wake_status(), camera_controller_recovery_status(), nano);
    return json_reply(n);
}

static esp_err_t begin_update(const rr_packet_t *p)
{
    if (p->length != 104 || s_updating || s_committed || camera_busy()) return ESP_ERR_INVALID_STATE;
    const esp_app_desc_t *app = esp_app_get_description();
    s_size = rr_u32(p->payload);
    if (rr_u32(p->payload + 4) != 1 ||
        memcmp(p->payload + 8, app->project_name, 32) != 0 ||
        !memchr(p->payload + 40, 0, 32) || p->payload[40] == 0) return ESP_ERR_INVALID_ARG;
    s_partition = esp_ota_get_next_update_partition(NULL);
    if (!s_partition || s_partition == esp_ota_get_running_partition() ||
        s_size < 288 || s_size > s_partition->size) return ESP_ERR_INVALID_SIZE;
    memcpy(s_version, p->payload + 40, 32);
    memcpy(s_sha, p->payload + 72, 32);
    /* Incremental erase bounds each stop-and-wait transaction. */
    esp_err_t err = esp_ota_begin(s_partition, OTA_WITH_SEQUENTIAL_WRITES, &s_ota);
    if (err != ESP_OK) return err;
    s_updating = true;
    s_offset = 0;
    mbedtls_sha256_init(&s_hash);
    if (mbedtls_sha256_starts(&s_hash, 0) != 0) { abort_update(); return ESP_FAIL; }
    return ESP_OK;
}
static esp_err_t update_data(const rr_packet_t *p)
{
    if (!s_updating || p->length <= 4 || p->length > 1028) return ESP_ERR_INVALID_STATE;
    size_t size = p->length - 4;
    if (rr_u32(p->payload) != s_offset || size > s_size - s_offset) return ESP_ERR_INVALID_SIZE;
    if (!s_offset) {
        /* IDF app descriptor follows the 24-byte image + 8-byte segment header. */
        if (size < 288 || p->payload[4] != 0xe9) return ESP_ERR_INVALID_ARG;
        esp_app_desc_t app;
        memcpy(&app, p->payload + 4 + 32, sizeof(app));
        if (app.magic_word != ESP_APP_DESC_MAGIC_WORD ||
            memcmp(app.project_name, esp_app_get_description()->project_name, 32) != 0 ||
            memcmp(app.version, s_version, 32) != 0) return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = esp_ota_write(s_ota, p->payload + 4, size);
    if (err == ESP_OK && mbedtls_sha256_update(&s_hash, p->payload + 4, size) != 0) err = ESP_FAIL;
    if (err != ESP_OK) { abort_update(); return err; }
    s_offset += (uint32_t)size;
    return ESP_OK;
}
static esp_err_t end_update(void)
{
    if (!s_updating || s_offset != s_size) return ESP_ERR_INVALID_STATE;
    uint8_t actual[32];
    if (mbedtls_sha256_finish(&s_hash, actual) != 0 || memcmp(actual, s_sha, 32) != 0) {
        abort_update(); return ESP_ERR_INVALID_CRC;
    }
    mbedtls_sha256_free(&s_hash);
    esp_err_t err = esp_ota_end(s_ota); // Validates the ESP image including chip compatibility.
    s_updating = false;
    if (err != ESP_OK) return err;
    esp_app_desc_t app;
    err = esp_ota_get_partition_description(s_partition, &app);
    if (err != ESP_OK) return err;
    if (memcmp(app.project_name, esp_app_get_description()->project_name, 32) ||
        memcmp(app.version, s_version, 32)) return ESP_ERR_INVALID_ARG;
    err = esp_ota_set_boot_partition(s_partition);
    s_committed = err == ESP_OK;
    return err;
}
static esp_err_t execute(const rr_packet_t *p)
{
    if (rr_reset_pending() && p->command != RR_HELLO && p->command != RR_INFO && p->command != RR_DIAGNOSTICS &&
        p->command != RR_TELEMETRY && p->command != RR_OSD_LAYOUT &&
        p->command != RR_REBOOT && p->command != RR_EXIT && p->command != RR_RESET) return ESP_ERR_INVALID_STATE;
    if (s_updating && p->command != RR_DATA && p->command != RR_END && p->command != RR_DIAGNOSTICS &&
        p->command != RR_ABORT && p->command != RR_INFO && p->command != RR_TELEMETRY &&
        p->command != RR_OSD_LAYOUT) return ESP_ERR_INVALID_STATE;
    if (p->command != RR_SET_CAMERA && p->command != RR_SET_SETTINGS &&
        p->command != RR_SET_OSD_LAYOUT && p->command != RR_RESET && p->command != RR_BEGIN && p->command != RR_DATA &&
        p->command != RR_CHOOSE && p->command != RR_DJI_WAKE && p->command != RR_SET_UART_DIRECTION && p->length)
        return ESP_ERR_INVALID_SIZE;
    if (picker_busy() && p->command != RR_HELLO && p->command != RR_INFO && p->command != RR_DIAGNOSTICS &&
        p->command != RR_TELEMETRY && p->command != RR_OSD_LAYOUT && p->command != RR_EXIT &&
        p->command != RR_NEARBY && p->command != RR_CHOOSE && p->command != RR_CANCEL_SCAN &&
        p->command != RR_SCAN) return ESP_ERR_INVALID_STATE;
    switch (p->command) {
    case RR_HELLO: case RR_INFO: return info();
    case RR_DJI_WAKE: {
        if (p->length != 8) return ESP_ERR_INVALID_SIZE;
        if (p->payload[0] > 1) return ESP_ERR_INVALID_ARG;
        camera_controller_state_t state;
        camera_controller_get_state(&state);
        if (s_camera != CAMERA_PROTOCOL_DJI_RSDK || s_committed || s_storage != ESP_OK ||
            state.profile_save_error || blocks_maintenance(&state) ||
            (p->payload[0] && (s_settings.link_paused || s_saved_settings.link_paused)))
            return ESP_ERR_INVALID_STATE;
        uint8_t peer[7];
        return wake_profile(peer, NULL, p);
    }
    case RR_TELEMETRY: return telemetry();
    case RR_DIAGNOSTICS: return diagnostics();
    case RR_SET_UART_DIRECTION: {
        if (p->length != 1) return ESP_ERR_INVALID_SIZE;
        if (p->payload[0] > RR_UART_REVERSED) return ESP_ERR_INVALID_ARG;
        if (s_committed || s_storage != ESP_OK || camera_busy()) return ESP_ERR_INVALID_STATE;
        nvs_handle_t h;
        esp_err_t err = nvs_open("rotorrec", NVS_READWRITE, &h);
        if (err != ESP_OK) return err;
        err = nvs_set_u32(h, "uart_dir", p->payload[0]);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
        if (err == ESP_OK) s_saved_uart_direction = p->payload[0];
        return err;
    }
    case RR_RESET:
        if (p->length != 1) return ESP_ERR_INVALID_SIZE;
        if (s_committed || camera_busy()) return ESP_ERR_INVALID_STATE;
        return rr_reset_request(p->payload[0]);
    case RR_WIFI_INFO: {
        char ssid[33], password[17];
        esp_err_t err = ground_wifi_credentials(ssid, password);
        if (err != ESP_OK) return err;
        int n = snprintf((char *)s_reply.payload + 4, RR_PAYLOAD_MAX - 4,
            "{\"ssid\":\"%s\",\"password\":\"%s\",\"url\":\"http://192.168.4.1\"}", ssid, password);
        return json_reply(n);
    }
    case RR_WIFI_ENTER: {
        if (s_committed || camera_busy()) return ESP_ERR_INVALID_STATE;
        bool pending; uint8_t remaining;
        if (management_stop_load(&pending, &remaining) != ESP_OK || pending) return ESP_ERR_INVALID_STATE;
        return ground_wifi_request(true);
    }
    case RR_RUN:
        if (!ground_wifi_active() || s_committed) return ESP_ERR_INVALID_STATE;
        return ground_wifi_request(false);
    case RR_OSD_LAYOUT:
        memcpy(s_reply.payload + 4, &s_layout, sizeof(s_layout));
        memcpy(s_reply.payload + 4 + sizeof(s_layout), &s_saved_layout, sizeof(s_saved_layout));
        s_reply.length = 4 + sizeof(s_layout) + sizeof(s_saved_layout);
        return ESP_OK;
    case RR_SET_OSD_LAYOUT: {
        if (s_storage != ESP_OK || s_updating || s_committed || camera_busy()) return ESP_ERR_INVALID_STATE;
        if (p->length != sizeof(rr_osd_layout_t)) return ESP_ERR_INVALID_ARG;
        rr_osd_layout_t candidate;
        memcpy(&candidate, p->payload, sizeof(candidate));
        if (!rr_osd_layout_valid(&candidate)) return ESP_ERR_INVALID_ARG;
        nvs_handle_t handle;
        esp_err_t err = nvs_open("rotorrec", NVS_READWRITE, &handle);
        if (err != ESP_OK) return err;
        err = nvs_set_blob(handle, "osd_v1", &candidate, sizeof(candidate));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
        if (err == ESP_OK) s_saved_layout = candidate;
        return err;
    }
    case RR_SET_CAMERA: {
        if (s_storage != ESP_OK || s_committed || camera_busy()) return ESP_ERR_INVALID_STATE;
        if (p->length != 1 || !valid_camera(p->payload[0])) return ESP_ERR_INVALID_ARG;
        if (atomic_flag_test_and_set(&s_stop_lock)) return ESP_ERR_INVALID_STATE;
        bool clear_stop = p->payload[0] != s_camera && (!s_stop_loaded || s_stop_saved || s_stop_storage != ESP_OK);
        nvs_handle_t handle;
        esp_err_t err = nvs_open("rotorrec", NVS_READWRITE, &handle);
        if (err == ESP_OK) {
            /* Stage the selection first. STOP is scoped to the running camera,
             * so a restart with the same model must retain its pending stop. */
            err = nvs_set_u32(handle, "camera_v1", p->payload[0]);
            if (err == ESP_OK && clear_stop) err = nvs_set_u64(handle, "stop_v1", 0);
            if (err == ESP_OK) err = nvs_commit(handle);
            nvs_close(handle);
            if (clear_stop) {
                s_stop_loaded = err == ESP_OK;
                if (s_stop_loaded) { s_stop_saved = 0; stop_result(ESP_OK); }
            }
        }
        atomic_flag_clear(&s_stop_lock);
        return err;
    }
    case RR_NEARBY:
        if (ground_wifi_active()) return ESP_ERR_INVALID_STATE;
        return json_reply(picker_report((char *)s_reply.payload + 4, RR_PAYLOAD_MAX - 4,
                                        (uint32_t)(esp_timer_get_time() / 1000)));
    case RR_CANCEL_SCAN:
        if (ground_wifi_active() || picker_pairing()) return ESP_ERR_INVALID_STATE;
        picker_cancel();
        return ESP_OK;
    case RR_SCAN: case RR_CHOOSE: {
        if (p->command == RR_CHOOSE && p->length != 5) return ESP_ERR_INVALID_SIZE;
        if (ground_wifi_active() || s_settings.link_paused || s_saved_settings.link_paused ||
            s_committed || s_storage != ESP_OK || camera_busy()) return ESP_ERR_INVALID_STATE;
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        if (p->command == RR_SCAN) return picker_begin(now) ? ESP_OK : ESP_ERR_INVALID_STATE;
        if (!picker_choose(rr_u32(p->payload), p->payload[4], now)) return ESP_ERR_INVALID_STATE;
        esp_err_t err = camera_controller_request_pairing();
        if (err != ESP_OK) picker_finish(false, false);
        return err;
    }
    case RR_PAIR:
        if (ground_wifi_active()) return ESP_ERR_INVALID_STATE;
        if (s_settings.link_paused || s_saved_settings.link_paused) return ESP_ERR_INVALID_STATE;
        if (s_committed || camera_busy()) return ESP_ERR_INVALID_STATE;
        /* The controller clears the durable STOP after checking readiness. */
        return camera_controller_request_pairing();
    case RR_SET_SETTINGS: {
        rr_settings_t candidate;
        if (p->length != 4 && p->length != 8) return ESP_ERR_INVALID_SIZE;
        if (!rr_settings_decode(rr_u32(p->payload), &candidate)) return ESP_ERR_INVALID_ARG;
        if (p->length == 4) {
            candidate.hilight_user = s_saved_settings.hilight_user;
            candidate.gopro_auto_wake = s_saved_settings.gopro_auto_wake;
            candidate.action2_auto_video = s_saved_settings.action2_auto_video;
        }
        /* Legacy clients can edit old fields without resetting new control options. */
        uint32_t control = p->length == 8 ? rr_u32(p->payload + 4) : rr_control_encode(&s_saved_settings);
        if (!rr_control_decode(control, &candidate)) return ESP_ERR_INVALID_ARG;
        return save_settings(candidate);
    }
    case RR_BEGIN: return begin_update(p);
    case RR_DATA: return update_data(p);
    case RR_END: return end_update();
    case RR_ABORT: abort_update(); return s_committed ? ESP_ERR_INVALID_STATE : ESP_OK;
    case RR_REBOOT:
        if (camera_busy()) return ESP_ERR_INVALID_STATE;
        return ground_wifi_active() ? ground_wifi_request(true) : ESP_OK;
    case RR_EXIT: return s_committed ? ESP_ERR_INVALID_STATE : ESP_OK;
    default: return ESP_ERR_NOT_SUPPORTED;
    }
}
static void send_reply(void)
{
    size_t size = rr_encode(&s_reply, s_wire);
    if (s_reply_writer) s_reply_writer(s_wire, size);
    else uart_write_bytes(UART_NUM_1, s_wire, size);
}
void management_feed(uint8_t byte)
{
    int64_t now = esp_timer_get_time();
    if (now - s_byte_time > 300000) s_parser.used = 0;
    s_byte_time = now;
    if (!rr_feed(&s_parser, byte, &s_request) || (s_request.command & 0x80)) return;
    const rr_packet_t *p = &s_request;
    if (!p->session) return;
    if (management_active() && p->session == s_session && p->sequence == s_sequence &&
        p->command == s_last.command && p->length == s_last.length &&
        memcmp(p->payload, s_last.payload, p->length) == 0) {
        s_activity = now; send_reply(); return;
    }
    if (!management_active()) {
        if (p->command != RR_HELLO || p->sequence != 0 || p->length) return;
        if (!management_ground_allowed()) {
            s_reply = (rr_packet_t){.command = p->command | 0x80, .session = p->session, .sequence = 0, .length = 4};
            rr_put32(s_reply.payload, ESP_ERR_INVALID_STATE); send_reply(); return;
        }
        s_session = p->session;
        s_sequence = 0;
        s_reset_control = true;
        atomic_store(&s_active, true);
        camera_controller_cancel_wake();
    } else if (p->session != s_session || s_sequence == UINT32_MAX || p->sequence != s_sequence + 1) {
        return; // Do not execute stale/reordered commands or let another client steal an update.
    }
    s_sequence = p->sequence;
    s_activity = now;
    s_reply = (rr_packet_t){.command = p->command | 0x80, .session = p->session,
                            .sequence = p->sequence, .length = 4};
    esp_err_t err = execute(p);
    rr_put32(s_reply.payload, (uint32_t)err);
    s_last = *p;
    send_reply();
    if (err == ESP_OK && (p->command == RR_REBOOT || p->command == RR_WIFI_ENTER || p->command == RR_RUN)) {
        if (s_reply_writer) management_schedule_restart();
        else { uart_wait_tx_done(UART_NUM_1, pdMS_TO_TICKS(1000)); esp_restart(); }
    }
    if (err == ESP_OK && p->command == RR_EXIT) {
        picker_cancel();
        atomic_store(&s_active, false);
    }
}
void management_tick(void)
{
    atomic_store(&s_serviced, true);
    if (picker_busy()) picker_tick((uint32_t)(esp_timer_get_time() / 1000));
    if (s_restart_at && esp_timer_get_time() >= s_restart_at) { esp_restart(); return; }
    if (!management_active() && atomic_exchange(&s_wifi_requested, false) && management_ground_allowed() && !camera_busy()) {
        bool pending; uint8_t remaining;
        if (management_stop_load(&pending, &remaining) == ESP_OK && !pending && ground_wifi_request(true) == ESP_OK) esp_restart();
    }
    /* NVS is owned by this UART task; BOOT only queues a request. */
    if (!management_active() && atomic_exchange(&s_resume_requested, false)) {
        rr_settings_t candidate = s_saved_settings;
        candidate.link_paused = false;
        if (s_settings.link_paused && save_settings(candidate) == ESP_OK) esp_restart();
    }
    if (management_active() && esp_timer_get_time() - s_activity > 30000000) {
        picker_cancel();
        abort_update();
        // Once committed, reboot into the verified image even if the final ACK was lost.
        if (s_committed) {
            if (ground_wifi_active()) (void)ground_wifi_request(true);
            esp_restart();
        }
        atomic_store(&s_active, false);
    }
}
