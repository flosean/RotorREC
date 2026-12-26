#include "dji_action2.h"
#include "dji_action2_status.h"
#include <stdatomic.h>

#include <stdlib.h>
#include <string.h>

#ifndef RR_ACTION2_HOST_TEST
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

#include "ble.h"
#include "connect_logic.h"
#endif

#define NVS_NAMESPACE "camlink"
#define MAC_KEY "a2_mac"
#define ADDRESS_TYPE_KEY "a2_type"
#define DUML_MAX_FRAME_LENGTH 64

static const char *TAG = "DJI_ACTION2";
static const uint8_t s_pair_request[] = {
    0x0f, '0', '0', '1', '7', '4', '9', '3', '1', '9', '2', '8', '6', '1', '0', '2',
    0x04, '5', '1', '6', '0',
};

static _Atomic(dji_action2_stage_t) s_stage;
static atomic_bool s_recording, s_record_pending, s_record_target, s_preparing;
static atomic_int s_last_result;
static portMUX_TYPE s_status_mux = portMUX_INITIALIZER_UNLOCKED;
static action2_status_t s_info;
static bool s_remembered;
static atomic_bool s_profile_busy, s_profile_save_error;
static atomic_bool s_selected_session;
static atomic_uint s_sequence = 0x0100;
static uint8_t s_mac[ESP_BD_ADDR_LEN];
static uint8_t s_address_type;
static TaskHandle_t s_keepalive_task;
static uint32_t s_official_heartbeat_replies;
static atomic_uint s_polled_status_replies;
static atomic_uchar s_polled_status_raw;
static volatile uint8_t s_sender = 0x02;
static volatile bool s_identity_probe_received;
static volatile bool s_identity_probe_waiting;
static atomic_bool s_record_state_received, s_saving;
static _Atomic(TickType_t) s_record_state_tick;
static TickType_t s_record_command_tick;
static uint16_t s_record_command_sequence;

static bool record_status_known(uint8_t raw)
{
    return raw == 0x01 || raw == 0x81 || raw == 0xc1;
}

static bool recording_fresh(void)
{
    return s_stage == DJI_ACTION2_READY && s_record_state_received &&
        (TickType_t)(xTaskGetTickCount() - s_record_state_tick) < pdMS_TO_TICKS(5000);
}
static dji_action2_disconnect_callback_t s_disconnect_callback;

static duml_rx_t s_rx;
static TickType_t s_rx_tick;
static void handle_frame(const uint8_t *data, size_t length);
static void notification_handler(const uint8_t *data, size_t length)
{
    TickType_t now = xTaskGetTickCount();
    if ((TickType_t)(now - s_rx_tick) >= pdMS_TO_TICKS(1000)) s_rx.used = 0;
    s_rx_tick = now;
    duml_rx_feed(&s_rx, data, length, handle_frame);
}

static esp_err_t send_duml_with_sequence(uint8_t receiver, uint16_t sequence,
                                         uint8_t flags, uint8_t command_set, uint8_t command_id,
                                         const uint8_t *payload, size_t payload_length)
{
    uint8_t frame[DUML_MAX_FRAME_LENGTH];
    size_t length = duml_build(frame, sizeof(frame), s_sender, receiver, sequence,
                               flags, command_set, command_id, payload, payload_length);
    if (length == 0) {
        return ESP_ERR_INVALID_SIZE;
    }
    return ble_write_without_response(s_ble_profile.conn_id, s_ble_profile.write_char_handle,
                                      frame, length);
}

static esp_err_t send_duml(uint8_t receiver, uint8_t flags, uint8_t command_set,
                           uint8_t command_id, const uint8_t *payload, size_t payload_length)
{
    return send_duml_with_sequence(receiver, (uint16_t)s_sequence++, flags, command_set, command_id,
                                   payload, payload_length);
}

static bool duml_self_test(void)
{
    static const uint8_t expected[] = {
        0x55, 0x22, 0x04, 0xea, 0x02, 0x07, 0x80, 0x92,
        0x40, 0x07, 0x45, 0x0f, 0x30, 0x30, 0x31, 0x37,
        0x34, 0x39, 0x33, 0x31, 0x39, 0x32, 0x38, 0x36,
        0x31, 0x30, 0x32, 0x04, 0x35, 0x31, 0x36, 0x30,
        0x2e, 0x42,
    };
    uint8_t frame[sizeof(expected)];
    duml_frame_t parsed;
    bool pairing_ok = duml_build(frame, sizeof(frame), 0x02, 0x07, 0x8092,
                      0x40, 0x07, 0x45, s_pair_request, sizeof(s_pair_request)) == sizeof(expected) &&
           memcmp(frame, expected, sizeof(expected)) == 0 && duml_parse(frame, sizeof(frame), &parsed) &&
           parsed.sequence == 0x8092 && parsed.payload_length == sizeof(s_pair_request);
    // Independent on-air fixture: official remote 02/70 query, capture frame 5840.
    static const uint8_t captured_query[] = {
        0x55, 0x0e, 0x04, 0x66, 0x53, 0x01, 0x04, 0x00,
        0x20, 0x02, 0x70, 0x01, 0x02, 0xb1,
    };
    static const uint8_t query[] = {0x01};
    action2_status_t test = {0};
    uint8_t battery_fixture[22] = {0};
    battery_fixture[21] = 40;
    bool status_ok = record_status_known(0x01) && record_status_known(0x81) &&
        record_status_known(0xc1) && !record_status_known(0xff) &&
        action2_read_battery(&test, battery_fixture, sizeof(battery_fixture), 0) &&
        !action2_read_battery(&test, battery_fixture, 21, 0);
    battery_fixture[21] = 101;
    status_ok = status_ok && !action2_read_battery(&test, battery_fixture, sizeof(battery_fixture), 0);
    return pairing_ok && status_ok &&
        duml_build(frame, sizeof(frame), 0x53, 0x01, 0x0400,
                   0x20, 0x02, 0x70, query, sizeof(query)) == sizeof(captured_query) &&
        memcmp(frame, captured_query, sizeof(captured_query)) == 0 &&
        duml_parse(captured_query, sizeof(captured_query), &parsed) &&
        parsed.command_set == 0x02 && parsed.command_id == 0x70 &&
        parsed.payload_length == 1 && parsed.payload[0] == 0x01;
}

static void remember_profile(void)
{
    ble_diagnostics_t diagnostics;
    nvs_handle_t handle;
    ble_get_diagnostics(&diagnostics);

    if (s_remembered && !s_profile_save_error && memcmp(s_mac, s_ble_profile.remote_bda, sizeof(s_mac)) == 0 &&
        s_address_type == diagnostics.address_type) {
        return;
    }

    memcpy(s_mac, s_ble_profile.remote_bda, sizeof(s_mac));
    s_address_type = diagnostics.address_type;
    s_remembered = true;
    ble_set_reconnect_target(s_mac, s_address_type);

    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        s_profile_save_error = true;
        ESP_LOGW(TAG, "Could not open Action 2 profile storage");
        return;
    }
    uint8_t target[7];
    memcpy(target, s_mac, 6);
    target[6] = s_address_type;
    esp_err_t result = nvs_set_blob(handle, "a2_target", target, sizeof(target));
    if (result == ESP_OK) {
        result = nvs_commit(handle);
    }
    nvs_close(handle);
    s_profile_save_error = result != ESP_OK;
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "Could not save Action 2 profile: %s", esp_err_to_name(result));
    }
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static action2_status_t read_status(void)
{
    portENTER_CRITICAL(&s_status_mux);
    action2_status_t copy = s_info;
    portEXIT_CRITICAL(&s_status_mux);
    return copy;
}

static void clear_status(void)
{
    portENTER_CRITICAL(&s_status_mux);
    s_info = (action2_status_t){0};
    portEXIT_CRITICAL(&s_status_mux);
    s_record_state_received = false;
    s_polled_status_raw = 0;
    s_saving = false;
    s_recording = false;
}

static bool standby(void)
{
    return recording_fresh() && !s_recording && !s_saving && !s_record_pending;
}

/* During a mode transition only the recording worker owns 02/EB. The
 * heartbeat and the independent 02/70 truth source continue throughout. */
static bool poll_info(uint8_t id, bool before_start)
{
    static const uint8_t mode[] = {6, 0xff, 1, 1, 0, 0, 0, 0, 0, 1, 0, 7, 0};
    static const uint8_t format[] = {1};
    const uint8_t *payload = id == A2_MODE ? mode : id == A2_FORMAT ? format : NULL;
    size_t n = id == A2_MODE ? sizeof(mode) : id == A2_FORMAT ? sizeof(format) : 0;
    uint16_t seq = (uint16_t)s_sequence++;
    uint32_t now = now_ms();
    portENTER_CRITICAL(&s_status_mux);
    a2_query_t *q = action2_query(&s_info, id);
    bool send = q && (before_start || !s_preparing) && s_stage == DJI_ACTION2_READY;
    if (send) *q = (a2_query_t){.sequence = seq, .pending = true, .sent_ms = now};
    portEXIT_CRITICAL(&s_status_mux);
    if (!send) return false;
    if (send_duml_with_sequence(1, seq, 0x20, 2, id, payload, n) == ESP_OK) return true;
    /* A failed write is not a silent camera. Never use legacy fallback on it. */
    portENTER_CRITICAL(&s_status_mux);
    if (q->sequence == seq) q->pending = false;
    portEXIT_CRITICAL(&s_status_mux);
    return false;
}

static void read_info(const duml_frame_t *f)
{
    uint32_t now = now_ms();
    portENTER_CRITICAL(&s_status_mux);
    bool accepted = action2_read_reply(&s_info, f, now);
    portEXIT_CRITICAL(&s_status_mux);
    if (!accepted && s_polled_status_replies < 10) {
        ESP_LOGI(TAG, "Ignored 02/%02x seq=%04x len=%u result=%d",
                 f->command_id, f->sequence, (unsigned)f->payload_length,
                 f->payload_length ? f->payload[0] : -1);
    }
}

/* Emit a compact sample on change or every 30 s so USB diagnosis doesn't
 * depend on seeing the first notifications after connection. */
static void log_status(unsigned cycle)
{
    static uint8_t last_mode, last_res, last_fps, last_battery;
    static uint32_t last_space;
    action2_status_t info = read_status();
    if (cycle % 60 != 0 && last_mode == info.mode && last_res == info.resolution &&
        last_fps == info.fps && last_battery == info.battery && last_space == info.free_mb) return;
    last_mode = info.mode;
    last_res = info.resolution;
    last_fps = info.fps;
    last_battery = info.battery;
    last_space = info.free_mb;
    camera_snapshot_t v;
    bool bat = action2_snapshot(&info, now_ms(), standby(), &v);
    ESP_LOGI(TAG, "A2 status=%02x mode=%s(%02x) format=%s(%02x/%02x) free=%ld/%ldMB remain=%lds",
             (unsigned)s_polled_status_raw, v.mode_valid ? v.mode : "--", info.mode,
             v.parameters_valid ? v.parameters : "--", info.resolution, info.fps,
             v.remain_capacity_valid ? (long)v.remain_capacity : -1L,
             v.total_capacity_valid ? (long)v.total_capacity : -1L,
             v.remain_time_valid ? (long)v.remain_time : -1L);
    if (bat) ESP_LOGI(TAG, "A2 battery=%u%% mv=%u temp_c10=%d raw_ma=%ld", v.battery,
                      v.battery_mv, v.battery_temp_c10, (long)v.battery_ma);
}

static void keepalive_task(void *argument)
{
    static const uint8_t keepalive[] = {1, 1};
    static const uint8_t status_query[] = {1};
    static const uint8_t battery_query[4] = {0};
    unsigned cycle = 0;
    uint32_t last_status = now_ms(), replies = s_polled_status_replies;
    bool recovering = false;
    (void)argument;

    while (s_stage == DJI_ACTION2_READY && connect_logic_get_state() == BLE_CONNECTED) {
        if (s_record_pending && (TickType_t)(xTaskGetTickCount() - s_record_command_tick) >= pdMS_TO_TICKS(3000)) {
            s_record_pending = false;
            s_last_result = -3;
            ESP_LOGW(TAG, "Record ACK timeout, no automatic retry");
        }
        if (replies != s_polled_status_replies) {
            replies = s_polled_status_replies;
            last_status = now_ms();
            recovering = false;
        }
        /* A live BLE connection can outlast the DUML session. Re-authenticate
         * once, then fall back to the existing saved-target reconnect worker. */
        if (!s_record_pending && !s_preparing && now_ms() - last_status >= 15000) {
            if (!recovering) {
                recovering = true;
                ESP_LOGW(TAG, "No 02/70 response, restoring Action 2 session");
                send_duml(7, 0x40, 7, 0x45, s_pair_request, sizeof(s_pair_request));
            } else if (now_ms() - last_status >= 20000) {
                if (connect_logic_ble_disconnect() == 0) break;
                last_status = now_ms();
            }
        }
        if (cycle % 2 == 0) {
            send_duml(0xf0, 0x40, 0, 0x2b, keepalive, sizeof(keepalive));
            send_duml(0x28, 0, 0, 0, NULL, 0);
        }
        send_duml(1, 0x20, 2, 0x70, status_query, sizeof(status_query));
        if (cycle % 4 == 3) send_duml(5, 0x20, 0x0d, 2, battery_query, sizeof(battery_query));
        if (cycle % 4 == 0) poll_info(A2_MODE, false);
        if (cycle % 4 == 2 && read_status().mode == A2_VIDEO) poll_info(A2_FORMAT, false);
        if (cycle % 6 == 1 && standby()) poll_info(A2_SPACE, false);
        log_status(cycle++);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    s_keepalive_task = NULL;
    vTaskDelete(NULL);
}

static void pair_complete(void)
{
    if (s_stage == DJI_ACTION2_READY) return;
    s_profile_busy = true;
    if (s_selected_session) s_record_state_received = false;
    s_stage = DJI_ACTION2_READY;
    if (!s_selected_session) remember_profile();
    s_profile_busy = false;
    if (s_keepalive_task == NULL) {
        if (xTaskCreate(keepalive_task, "action2_keepalive", 4096, NULL, 4, &s_keepalive_task) != pdPASS)
            connect_logic_ble_disconnect();
    }
}

static void disconnect_handler(void)
{
    s_rx.used = 0;
    ESP_LOGI(TAG, "Session ended: heartbeat replies=%lu status replies=%lu",
             (unsigned long)s_official_heartbeat_replies, (unsigned long)s_polled_status_replies);
    s_stage = DJI_ACTION2_IDLE;
    s_record_pending = false;
    if (s_disconnect_callback != NULL) {
        s_disconnect_callback();
    }
}

static void handle_frame(const uint8_t *data, size_t length)
{
    duml_frame_t frame;
    if (!duml_parse(data, length, &frame)) {
        if (length > 0 && data[0] == 0x55) {
            ESP_LOGW(TAG, "Ignored invalid DUML frame len=%u", (unsigned)length);
        }
        return;
    }

    if (frame.flags == 0xc0 && frame.command_set == 0x07 && frame.command_id == 0x19 &&
        data[4] == 0x07 && data[5] == 0x02 && s_identity_probe_waiting) {
        ESP_LOGI(TAG, "07/19 identity probe reply len=%u",
                 (unsigned)frame.payload_length);
        ESP_LOG_BUFFER_HEX_LEVEL(TAG, frame.payload, frame.payload_length, ESP_LOG_INFO);
        static const uint8_t observed_reply[] = {0x00, 0xff, 0x55, 0x53, 0x00};
        if (frame.payload_length == sizeof(observed_reply) &&
            memcmp(frame.payload, observed_reply, sizeof(observed_reply)) == 0) {
            s_sender = 0x53;
            ESP_LOGI(TAG, "Experimental remote sender selected: 0x53");
        }
        s_identity_probe_received = true;
    } else if (frame.flags == 0xc0 && frame.command_set == 0x0d && frame.command_id == 0x02 &&
               data[4] == 0x05 && data[5] == s_sender) {
        uint32_t now = now_ms();
        portENTER_CRITICAL(&s_status_mux);
        action2_read_battery(&s_info, frame.payload, frame.payload_length, now);
        portEXIT_CRITICAL(&s_status_mux);
    } else if (frame.flags == 0xc0 && frame.command_set == 2 && data[4] == 1 && data[5] == s_sender &&
               (frame.command_id == A2_MODE || frame.command_id == A2_FORMAT || frame.command_id == A2_SPACE)) {
        read_info(&frame);
    } else if (frame.flags == 0xc0 && frame.command_set == 0x00 && frame.command_id == 0x00 &&
        frame.payload_length >= 1 && data[4] == 0x28 && data[5] == s_sender) {
        ++s_official_heartbeat_replies;
        if (s_official_heartbeat_replies == 1 || frame.payload[0] != 0) {
            ESP_LOGI(TAG, "Official heartbeat probe reply: result=0x%02x", frame.payload[0]);
        }
    } else if (frame.flags == 0xc0 && frame.command_set == 0x02 && frame.command_id == 0x70 &&
               frame.payload_length >= 6 && frame.payload[0] == 0 &&
               data[4] == 0x01 && data[5] == s_sender) {
        bool known = record_status_known(frame.payload[1]);
        if (known) {
            s_saving = frame.payload[1] == 0xc1;
            s_recording = frame.payload[1] == 0x81;
        }
        uint8_t previous = s_polled_status_raw;
        s_polled_status_raw = frame.payload[1];
        s_record_state_tick = xTaskGetTickCount();
        s_record_state_received = known;
        ++s_polled_status_replies;
        if (previous != frame.payload[1]) {
            if (frame.payload[1] != 1) {
                portENTER_CRITICAL(&s_status_mux);
                s_info.has_space = s_info.space_query.pending = false;
                portEXIT_CRITICAL(&s_status_mux);
            }
            ESP_LOGI(TAG, "02/70 raw status=%02x %02x %02x %02x %02x",
                     frame.payload[1], frame.payload[2], frame.payload[3],
                     frame.payload[4], frame.payload[5]);
        }
    } else if (frame.flags == 0x40 && frame.command_set == 0x07 && frame.command_id == 0x46 &&
        frame.payload_length >= 1 && frame.payload[0] == 0x01) {
        send_duml_with_sequence(0x07, frame.sequence, 0xc0, 0x07, 0x46,
                                frame.payload, 1);
        ESP_LOGI(TAG, "Pairing approved and acknowledged");
        pair_complete();
    } else if (frame.flags == 0xc0 && frame.command_set == 0x07 && frame.command_id == 0x45 &&
               frame.payload_length >= 2 && frame.payload[1] == 0x01) {
        ESP_LOGI(TAG, "Previously paired session accepted");
        pair_complete();
    } else if (frame.flags == 0xc0 && frame.command_set == 0x02 && frame.command_id == 0x02 &&
               frame.payload_length >= 1 && s_record_pending &&
               frame.sequence == s_record_command_sequence &&
               data[4] == 0x01 && data[5] == s_sender) {
        s_last_result = frame.payload[0];
        /* ACK confirms the command, not the recording state. 02/70 supplies that. */
        if (frame.payload[0] == 0x00) s_record_state_received = false;
        s_record_pending = false;
        ESP_LOGI(TAG, "Record command ACK: target=%s result=0x%02x; awaiting camera status",
                 s_record_target ? "ON" : "OFF", frame.payload[0]);
    }
}

void dji_action2_init(dji_action2_disconnect_callback_t disconnect_callback)
{
    if (!duml_self_test()) {
        ESP_LOGE(TAG, "DUML codec self-test failed");
        abort();
    }
    ESP_LOGI(TAG, "DUML codec self-test passed");
    s_disconnect_callback = disconnect_callback;
    dji_action2_reset();
}

void dji_action2_load_profile(void)
{
    nvs_handle_t handle;
    size_t mac_size = sizeof(s_mac);
    uint8_t address_type = 0;

    s_remembered = false;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return;
    }
    uint8_t target[7];
    size_t size = sizeof(target);
    bool found = nvs_get_blob(handle, "a2_target", target, &size) == ESP_OK &&
                 size == sizeof(target) && target[6] <= BLE_ADDR_TYPE_RANDOM;
    if (found) {
        memcpy(s_mac, target, 6);
        address_type = target[6];
    } else {
        found = nvs_get_blob(handle, MAC_KEY, s_mac, &mac_size) == ESP_OK && mac_size == sizeof(s_mac) &&
                nvs_get_u8(handle, ADDRESS_TYPE_KEY, &address_type) == ESP_OK;
    }
    nvs_close(handle);

    if (found) {
        s_address_type = address_type;
        s_remembered = true;
        ble_set_reconnect_target(s_mac, s_address_type);
        ESP_LOGI(TAG, "Remembered %02X:%02X:%02X:%02X:%02X:%02X type=%u",
                 s_mac[0], s_mac[1], s_mac[2], s_mac[3], s_mac[4], s_mac[5], s_address_type);
    }
}

bool dji_action2_get_profile(uint8_t address[ESP_BD_ADDR_LEN], uint8_t *address_type)
{
    if (!s_remembered) {
        return false;
    }
    if (address != NULL) {
        memcpy(address, s_mac, sizeof(s_mac));
    }
    if (address_type != NULL) {
        *address_type = s_address_type;
    }
    return true;
}

void dji_action2_reset(void)
{
    s_rx.used = 0;
    s_stage = DJI_ACTION2_IDLE;
    s_recording = false;
    s_record_pending = false;
    s_record_target = false;
    s_last_result = 0;
    clear_status();
    s_sender = 0x02;
    s_identity_probe_waiting = false;
    s_identity_probe_received = false;
}

void dji_action2_detach(void)
{
    ble_set_notify_callback(NULL);
    ble_set_state_callback(NULL);
    s_stage = DJI_ACTION2_IDLE;
    s_record_pending = false;
}

esp_err_t dji_action2_trigger_pairing(void)
{
    static const uint8_t trigger[] = {0x01, 0x00};
    static const uint8_t session_wake[] = {0x04, 0x00};

    if (connect_logic_get_state() != BLE_CONNECTED ||
        s_ble_profile.notify_char_handle == 0 || s_ble_profile.write_char_handle == 0) {
        s_last_result = -1;
        s_stage = DJI_ACTION2_REJECTED;
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t result = ble_write_with_response(s_ble_profile.conn_id,
                                                s_ble_profile.notify_char_handle,
                                                trigger, sizeof(trigger));
    vTaskDelay(pdMS_TO_TICKS(200));
    if (result == ESP_OK) {
        // Official capture starts with 02 -> 07, flags 40, 07/19, empty payload.
        // Controlled experiment: select the observed official sender only for
        // the exact captured reply. Unknown/absent replies retain sender 02.
        s_sender = 0x02;
        s_identity_probe_received = false;
        s_identity_probe_waiting = true;
        esp_err_t probe_result = send_duml(0x07, 0x40, 0x07, 0x19, NULL, 0);
        ESP_LOGI(TAG, "07/19 identity probe sent: %s", esp_err_to_name(probe_result));
        for (unsigned attempt = 0; probe_result == ESP_OK &&
             !s_identity_probe_received && attempt < 20 &&
             connect_logic_get_state() == BLE_CONNECTED; ++attempt) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        s_identity_probe_waiting = false;
        ESP_LOGI(TAG, "Pairing with sender=0x%02x (identifier unchanged)", s_sender);
    }
    if (result == ESP_OK) {
        result = send_duml(0xf0, 0x40, 0x00, 0x2b, session_wake, sizeof(session_wake));
    }
    vTaskDelay(pdMS_TO_TICKS(120));
    if (result == ESP_OK) {
        s_stage = DJI_ACTION2_WAITING_APPROVAL;
        result = send_duml(0x07, 0x40, 0x07, 0x45, s_pair_request, sizeof(s_pair_request));
    }
    if (result != ESP_OK) s_stage = DJI_ACTION2_REJECTED;
    ESP_LOGI(TAG, "Session pairing request: %s", esp_err_to_name(result));
    return result;
}

static esp_err_t begin_session(bool selected)
{
    s_selected_session = selected;
    clear_status();
    s_official_heartbeat_replies = 0;
    s_polled_status_replies = 0;
    s_polled_status_raw = 0;
    s_stage = DJI_ACTION2_SESSION_SETUP;
    s_record_pending = false;
    ble_set_notify_callback(notification_handler);
    ble_set_state_callback(disconnect_handler);

    if (s_ble_profile.read_char_handle != 0) {
        ble_register_notify(s_ble_profile.conn_id, s_ble_profile.read_char_handle);
        ble_read(s_ble_profile.conn_id, s_ble_profile.read_char_handle);
    }
    ble_read(s_ble_profile.conn_id, s_ble_profile.notify_char_handle);
    ble_register_notify(s_ble_profile.conn_id, s_ble_profile.write_char_handle);
    ble_read(s_ble_profile.conn_id, s_ble_profile.write_char_handle);
    return dji_action2_trigger_pairing();
}

esp_err_t dji_action2_begin_session(void) { return begin_session(false); }
esp_err_t dji_action2_begin_selected(void) { return begin_session(true); }

bool dji_action2_confirm_selected(void)
{
    if (!s_selected_session || s_stage != DJI_ACTION2_READY || !recording_fresh()) return false;
    remember_profile();
    return true;
}

static bool refresh_mode(uint8_t *mode)
{
    if (!poll_info(A2_MODE, true)) return false;
    for (unsigned i = 0; i < 20 && s_stage == DJI_ACTION2_READY; ++i) {
        vTaskDelay(pdMS_TO_TICKS(25));
        action2_status_t info = read_status();
        if (!info.mode_query.pending) {
            if (!info.mode_query.answered) return false;
            *mode = info.mode;
            return true;
        }
    }
    return false;
}

static bool prepare_video(bool auto_video)
{
    uint8_t mode;
    if (!refresh_mode(&mode)) {
        /* Older firmware may only implement 02/70. Never override a previously
         * observed mode or attempt a mode write on an unconfirmed reply. */
        action2_status_t info = read_status();
        return !info.has_mode && info.mode_query.pending && !auto_video && standby();
    }
    if (mode == A2_VIDEO) return standby();
    if (mode != A2_PHOTO || !auto_video || !standby()) return false;
    const uint8_t video = A2_VIDEO;
    unsigned before = s_polled_status_replies;
    if (send_duml(1, 0x40, 2, 0xe1, &video, 1) != ESP_OK) return false;
    /* Write once. Only proceed after BOTH new video mode and idle status. */
    for (unsigned i = 0; i < 4 && s_stage == DJI_ACTION2_READY; ++i) {
        vTaskDelay(pdMS_TO_TICKS(250));
        if (refresh_mode(&mode) && mode == A2_VIDEO && before != s_polled_status_replies)
            return standby();
    }
    return false;
}

static bool storage_ok(void)
{
    action2_status_t info = read_status();
    camera_snapshot_t snapshot;
    action2_snapshot(&info, now_ms(), true, &snapshot);
    return !camera_start_blocked(CAMERA_PROTOCOL_DJI_ACTION2, &snapshot);
}

static bool check_start_storage(void)
{
    /* The mode readback may have invalidated 02/71. Check the active medium
     * after switching. A silent legacy camera may only implement 02/70. */
    if (!standby() || !poll_info(A2_SPACE, true)) return false;
    for (unsigned i = 0; i < 20 && standby(); ++i) {
        action2_status_t info = read_status();
        if (!info.space_query.pending) return info.space_query.answered && storage_ok();
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    action2_status_t info = read_status();
    return standby() && (info.space_query.answered || (!info.space_supported && info.space_query.pending))
        && storage_ok();
}

esp_err_t dji_action2_set_recording(bool start, bool auto_video)
{
    if (s_record_pending || !recording_fresh() || s_saving || s_preparing) {
        s_last_result = -1;
        return ESP_ERR_INVALID_STATE;
    }
    if (s_recording == start) return ESP_OK;
    if (start) {
        s_preparing = true;
        bool ready = storage_ok() && prepare_video(auto_video) && check_start_storage();
        s_preparing = false;
        if (!ready || !standby()) {
            s_last_result = -1;
            return ESP_ERR_INVALID_STATE;
        }
    }
    uint8_t payload = start ? 0x01 : 0x00;
    s_record_target = start;
    s_record_command_sequence = (uint16_t)s_sequence++;
    s_record_command_tick = xTaskGetTickCount();
    s_record_pending = true;
    s_record_state_received = false;
    s_last_result = 0;
    esp_err_t result = send_duml_with_sequence(0x01, s_record_command_sequence,
                                              0x40, 0x02, 0x02, &payload, sizeof(payload));
    if (result != ESP_OK) {
        s_record_pending = false;
        s_last_result = -2;
    }
    ESP_LOGI(TAG, "Record %s: %s", start ? "START" : "STOP", esp_err_to_name(result));
    return result;
}

bool dji_action2_is_ready(void)
{
    return s_stage == DJI_ACTION2_READY;
}

void dji_action2_get_state(dji_action2_state_t *state)
{
    if (state == NULL) {
        return;
    }
    ble_diagnostics_t diagnostics;
    ble_get_diagnostics(&diagnostics);
    *state = (dji_action2_state_t) {
        .stage = s_stage,
        .recording = s_recording,
        .recording_valid = recording_fresh(),
        .saving = s_saving,
        .command_pending = s_record_pending || s_preparing || s_profile_busy,
        .profile_save_error = s_profile_save_error,
        .last_command_result = s_last_result,
        .rssi = diagnostics.rssi,
    };
    if (state->stage == DJI_ACTION2_READY) {
        action2_status_t info = read_status();
        state->battery_valid = action2_snapshot(&info, now_ms(), standby(), &state->snapshot);
        state->snapshot.starting = s_polled_status_raw == 0x41 &&
            (TickType_t)(xTaskGetTickCount() - s_record_state_tick) < pdMS_TO_TICKS(5000);
    }
}
