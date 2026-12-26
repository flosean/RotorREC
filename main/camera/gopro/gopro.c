#include "gopro.h"
#include "gopro_protocol.h"
#include "camera_picker.h"
#include "management/management.h"

#include <stdatomic.h>
#include <string.h>
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "GOPRO";
/* A single worker owns the connection, packet assemblers and all GATT writes. */
typedef enum {
    EV_REGISTER, EV_SCAN_PARAMS, EV_SCAN_START, EV_SCAN_STOP, EV_SCAN_RESULT,
    EV_OPEN, EV_AUTH, EV_SERVICE, EV_SEARCH_DONE, EV_NOTIFY_REGISTER,
    EV_DESCRIPTOR, EV_WRITE, EV_NOTIFY, EV_DISCONNECT,
} event_kind_t;
typedef struct {
    event_kind_t kind;
    int status;
    esp_gatt_if_t interface;
    uint16_t conn, handle, end, length;
    esp_bd_addr_t address;
    uint8_t address_type;
    int8_t rssi;
    uint8_t data[244];
} event_t;

typedef enum { GP_STOP, GP_START, GP_HILIGHT } gp_request_t;
static QueueHandle_t s_events, s_commands;
static TaskHandle_t s_worker;
static atomic_bool s_overflow, s_pair_requested, s_tags_disabled;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static camera_controller_state_t s_state;
static TickType_t s_status_tick;
static TickType_t s_format_tick;
static bool s_all_status = true, s_format_enabled = true, s_format_valid;
static const gopro_requests_t *s_requests = &gopro_legacy;
static const uint8_t *s_keepalive;
static char s_format[21];
static esp_gatt_if_t s_interface = ESP_GATT_IF_NONE;
static uint16_t s_conn;
static bool s_connected, s_auto_wake;
static atomic_bool s_remembered;
static esp_bd_addr_t s_address;
static uint8_t s_address_type;
static uint16_t s_service_start[2], s_service_end[2];
/* Command, settings, query, network-management request/response pairs. */
static uint16_t s_write[4], s_notify[4];
static gopro_rx_t s_rx[4];
static esp_ble_scan_params_t s_scan = {
    .scan_type = BLE_SCAN_TYPE_ACTIVE,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
    .scan_interval = 0x50, .scan_window = 0x30,
    .scan_duplicate = BLE_SCAN_DUPLICATE_ENABLE,
};

static void post(const event_t *event)
{
    if (xQueueSend(s_events, event, 0) != pdTRUE) atomic_store(&s_overflow, true);
}

static esp_bt_uuid_t gp_uuid(uint16_t id)
{
    esp_bt_uuid_t uuid = {.len = ESP_UUID_LEN_128, .uuid.uuid128 = {
        0x1b, 0xc5, 0xd5, 0xa5, 0x02, 0x00, 0x46, 0x90,
        0xe3, 0x11, 0x8d, 0xaa, 0, 0, 0xf9, 0xb5,
    }};
    uuid.uuid.uuid128[12] = id & 0xff;
    uuid.uuid.uuid128[13] = id >> 8;
    return uuid;
}

static void gap_callback(esp_gap_ble_cb_event_t kind, esp_ble_gap_cb_param_t *p)
{
    bool candidate = kind == ESP_GAP_BLE_SCAN_RESULT_EVT &&
        p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT &&
        p->scan_rst.adv_data_len <= sizeof(p->scan_rst.ble_adv) &&
        gopro_advertisement(p->scan_rst.ble_adv, p->scan_rst.adv_data_len, false, s_auto_wake);
    if (picker_gap(kind, p, candidate)) return;
    event_t event = {0};
    switch (kind) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
        event.kind = EV_SCAN_PARAMS; event.status = p->scan_param_cmpl.status; break;
    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
        event.kind = EV_SCAN_START; event.status = p->scan_start_cmpl.status; break;
    case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
        event.kind = EV_SCAN_STOP; event.status = p->scan_stop_cmpl.status; break;
    case ESP_GAP_BLE_SCAN_RESULT_EVT:
        if (p->scan_rst.search_evt != ESP_GAP_SEARCH_INQ_RES_EVT ||
            !gopro_advertisement(p->scan_rst.ble_adv, p->scan_rst.adv_data_len,
                                 s_remembered, s_auto_wake)) return;
        event.kind = EV_SCAN_RESULT;
        memcpy(event.address, p->scan_rst.bda, sizeof(event.address));
        event.address_type = p->scan_rst.ble_addr_type;
        event.rssi = p->scan_rst.rssi;
        break;
    case ESP_GAP_BLE_SEC_REQ_EVT:
        esp_ble_gap_security_rsp(p->ble_security.ble_req.bd_addr,
                                 !memcmp(s_address, p->ble_security.ble_req.bd_addr, 6));
        return;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        event.kind = EV_AUTH;
        event.status = p->ble_security.auth_cmpl.success ? 0 : ESP_FAIL;
        memcpy(event.address, p->ble_security.auth_cmpl.bd_addr, sizeof(event.address));
        break;
    default: return;
    }
    post(&event);
}

static void gatt_callback(esp_gattc_cb_event_t kind, esp_gatt_if_t interface,
                          esp_ble_gattc_cb_param_t *p)
{
    event_t event = {.interface = interface};
    switch (kind) {
    case ESP_GATTC_REG_EVT:
        event.kind = EV_REGISTER; event.status = p->reg.status; break;
    case ESP_GATTC_OPEN_EVT:
        event.kind = EV_OPEN; event.status = p->open.status; event.conn = p->open.conn_id;
        if (event.status == ESP_GATT_OK && memcmp(s_address, p->open.remote_bda, 6)) {
            esp_ble_gattc_close(interface, event.conn);
            event.status = ESP_FAIL;
        }
        break;
    case ESP_GATTC_SEARCH_RES_EVT: {
        esp_bt_uuid_t management = gp_uuid(0x0090);
        const esp_bt_uuid_t *uuid = &p->search_res.srvc_id.uuid;
        if (uuid->len == ESP_UUID_LEN_16 && uuid->uuid.uuid16 == 0xfea6) event.status = 0;
        else if (uuid->len == ESP_UUID_LEN_128 &&
                 memcmp(uuid->uuid.uuid128, management.uuid.uuid128, 16) == 0) event.status = 1;
        else return;
        event.kind = EV_SERVICE; event.conn = p->search_res.conn_id;
        event.handle = p->search_res.start_handle; event.end = p->search_res.end_handle;
        break;
    }
    case ESP_GATTC_SEARCH_CMPL_EVT:
        event.kind = EV_SEARCH_DONE; event.status = p->search_cmpl.status;
        event.conn = p->search_cmpl.conn_id; break;
    case ESP_GATTC_REG_FOR_NOTIFY_EVT:
        event.kind = EV_NOTIFY_REGISTER; event.status = p->reg_for_notify.status;
        event.handle = p->reg_for_notify.handle; break;
    case ESP_GATTC_WRITE_DESCR_EVT:
        event.kind = EV_DESCRIPTOR; event.status = p->write.status;
        event.conn = p->write.conn_id; event.handle = p->write.handle; break;
    case ESP_GATTC_WRITE_CHAR_EVT:
        event.kind = EV_WRITE; event.status = p->write.status;
        event.conn = p->write.conn_id; event.handle = p->write.handle; break;
    case ESP_GATTC_NOTIFY_EVT:
        if (p->notify.value_len > sizeof(event.data)) {
            atomic_store(&s_overflow, true); return;
        }
        event.kind = EV_NOTIFY; event.conn = p->notify.conn_id;
        event.handle = p->notify.handle; event.length = p->notify.value_len;
        memcpy(event.data, p->notify.value, event.length); break;
    case ESP_GATTC_DISCONNECT_EVT:
        event.kind = EV_DISCONNECT; event.conn = p->disconnect.conn_id; break;
    default: return;
    }
    post(&event);
}

static void phase(camera_phase_t value)
{
    portENTER_CRITICAL(&s_mux);
    s_state.phase = value;
    if (value != CAMERA_PHASE_READY) {
        s_state.recording_valid = false;
        s_state.battery_valid = false;
        s_state.snapshot.valid = false;
    }
    s_state.link_connected = s_connected;
    portEXIT_CRITICAL(&s_mux);
}

/* Process connection-wide events even while awaiting a command response. */
static bool next_event(event_t *event, TickType_t deadline)
{
    while ((int32_t)(deadline - xTaskGetTickCount()) > 0) {
        if (atomic_load(&s_overflow)) return false;
        if (xQueueReceive(s_events, event, pdMS_TO_TICKS(50)) != pdTRUE) continue;
        if (event->kind == EV_DISCONNECT) {
            if (s_connected && event->conn == s_conn) {
                s_connected = false;
                phase(CAMERA_PHASE_RECONNECTING);
                return false;
            }
            continue;
        }
        if (event->kind == EV_SERVICE) {
            s_service_start[event->status] = event->handle;
            s_service_end[event->status] = event->end;
            continue;
        }
        return true;
    }
    return false;
}

static bool wait_event(event_kind_t kind, uint16_t handle, uint32_t timeout, event_t *out)
{
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout);
    while (next_event(out, deadline)) {
        if (out->kind == kind && (!handle || out->handle == handle)) return out->status == 0;
    }
    return false;
}

/* No shutter retries: a missing response has an unknown outcome. Reconnect
 * before another command so a late reply cannot acknowledge the next request. */
typedef enum { EXCHANGE_FAILED, EXCHANGE_REPLIED, EXCHANGE_NO_REPLY } exchange_result_t;
static exchange_result_t exchange(unsigned channel, const uint8_t *packet, uint32_t timeout)
{
    /* All outgoing packets use the one-byte BLE length header. */
    memset(&s_rx[channel], 0, sizeof(s_rx[channel]));
    if (!s_connected || esp_ble_gattc_write_char(s_interface, s_conn, s_write[channel],
            packet[0] + 1, (uint8_t *)packet, ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE) != ESP_OK)
        return EXCHANGE_FAILED;
    bool written = false, replied = false;
    event_t event;
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(timeout);
    while (next_event(&event, deadline)) {
        if (event.kind == EV_WRITE && event.handle == s_write[channel] && event.conn == s_conn) {
            if (event.status != ESP_GATT_OK) return EXCHANGE_FAILED;
            written = true;
        } else if (!replied && event.kind == EV_NOTIFY && event.handle == s_notify[channel] && event.conn == s_conn) {
            int result = gopro_rx_feed(&s_rx[channel], event.data, event.length);
            if (result < 0) return EXCHANGE_FAILED;
            if (result == 1 && gopro_reply_matches(packet[1], s_rx[channel].data, s_rx[channel].used))
                replied = true;
        }
        if (written && replied) return EXCHANGE_REPLIED;
    }
    return written && !replied && s_rx[channel].used == 0 && s_connected && !atomic_load(&s_overflow)
        ? EXCHANGE_NO_REPLY : EXCHANGE_FAILED;
}

static bool keepalive(void)
{
    if (exchange(1, s_keepalive, 3000) != EXCHANGE_REPLIED) return false;
    if (gopro_keepalive_ok(s_rx[1].data, s_rx[1].used)) return true;
    /* 0x5B is also documented as a dedicated command on the Setting UUID.
     * Try that form once on explicit rejection, never after an ambiguous write. */
    if (s_keepalive != gopro_extended.keepalive) return false;
    s_keepalive = gopro_legacy.keepalive;
    ESP_LOGW(TAG, "Extended keepalive rejected, trying command 0x5B");
    return exchange(1, s_keepalive, 3000) == EXCHANGE_REPLIED &&
           gopro_keepalive_ok(s_rx[1].data, s_rx[1].used);
}

static void load_profile(void)
{
    nvs_handle_t nvs;
    s_remembered = false;
    size_t size = sizeof(s_address);
    if (nvs_open("gopro", NVS_READONLY, &nvs) != ESP_OK) return;
    uint8_t target[7];
    size_t n = sizeof(target);
    if (nvs_get_blob(nvs, "target", target, &n) == ESP_OK && n == sizeof(target) && target[6] <= 1) {
        memcpy(s_address, target, 6);
        s_address_type = target[6];
        s_remembered = true;
    } else {
        s_remembered = nvs_get_blob(nvs, "address", s_address, &size) == ESP_OK &&
            size == sizeof(s_address) && nvs_get_u8(nvs, "type", &s_address_type) == ESP_OK;
    }
    nvs_close(nvs);
}

static bool save_profile(void)
{
    nvs_handle_t nvs;
    if (nvs_open("gopro", NVS_READWRITE, &nvs) != ESP_OK) return false;
    uint8_t target[7];
    memcpy(target, s_address, 6);
    target[6] = s_address_type;
    esp_err_t result = nvs_set_blob(nvs, "target", target, sizeof(target));
    if (result == ESP_OK) result = nvs_commit(nvs);
    nvs_close(nvs);
    if (result != ESP_OK) ESP_LOGW(TAG, "Profile save failed: %s", esp_err_to_name(result));
    return result == ESP_OK;
}

static void disconnect_camera(void)
{
    s_format_valid = false;
    phase(CAMERA_PHASE_RECONNECTING);
    /* Allow disconnect cleanup even when the event queue overflowed. */
    atomic_store(&s_overflow, false);
    if (s_connected) {
        esp_ble_gattc_close(s_interface, s_conn);
        event_t event;
        /* next_event consumes disconnect and invalidates the snapshot. */
        TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(3000);
        while (s_connected && next_event(&event, deadline)) {}
    }
    s_connected = false;
    phase(CAMERA_PHASE_RECONNECTING);
    for (unsigned i = 0; i < 4; ++i) {
        if (s_notify[i]) esp_ble_gattc_unregister_for_notify(s_interface, s_address, s_notify[i]);
        s_notify[i] = s_write[i] = 0;
    }
    memset(s_rx, 0, sizeof(s_rx));
}

static bool connect_camera(void)
{
    event_t event;
    phase(s_remembered ? CAMERA_PHASE_RECONNECTING : CAMERA_PHASE_SCANNING);
    atomic_store(&s_overflow, false);
    xQueueReset(s_events);
    /* Only the first automatic scan of a saved camera uses a full window. */
    static bool first_scan = true;
    if (s_scan.scan_window != 0x30 && (!first_scan || !s_remembered)) {
        s_scan.scan_window = 0x30;
        if (esp_ble_gap_set_scan_params(&s_scan) != ESP_OK ||
            !wait_event(EV_SCAN_PARAMS, 0, 5000, &event)) {
            s_scan.scan_window = s_scan.scan_interval; /* Retry configuration next time. */
            return false;
        }
    }
    first_scan = false;
    if (esp_ble_gap_start_scanning(10) != ESP_OK) return false;
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(10500);
    bool found = false;
    while (next_event(&event, deadline)) {
        if (atomic_load(&s_pair_requested) || (picker_busy() && !picker_pairing())) break;
        if (event.kind == EV_SCAN_START && event.status != 0) break;
        if (event.kind != EV_SCAN_RESULT || !picker_matches(event.address, event.address_type) ||
            (s_remembered && (s_address_type != event.address_type ||
                              memcmp(s_address, event.address, sizeof(s_address)) != 0))) continue;
        memcpy(s_address, event.address, sizeof(s_address));
        s_address_type = event.address_type;
        portENTER_CRITICAL(&s_mux);
        s_state.rssi = event.rssi;
        portEXIT_CRITICAL(&s_mux);
        found = true;
        break;
    }
    if (esp_ble_gap_stop_scanning() == ESP_OK) wait_event(EV_SCAN_STOP, 0, 1000, &event);
    if (!found) return false;
    phase(CAMERA_PHASE_VERIFYING);
    if (esp_ble_gattc_open(s_interface, s_address, s_address_type, true) != ESP_OK) return false;
    if (!wait_event(EV_OPEN, 0, 15000, &event)) {
        esp_ble_gattc_cancel_open_params_t cancel = {.gattc_if = s_interface};
        memcpy(cancel.remote_bda, s_address, sizeof(s_address));
        esp_ble_gattc_cancel_open(&cancel);
        esp_ble_gap_disconnect(s_address);
        return false;
    }
    s_conn = event.conn;
    s_connected = true;
    phase(CAMERA_PHASE_VERIFYING); /* Publish the live BLE link before session setup. */
    if (esp_ble_set_encryption(s_address, ESP_BLE_SEC_ENCRYPT) != ESP_OK ||
        !wait_event(EV_AUTH, 0, 20000, &event) || memcmp(event.address, s_address, 6)) {
        phase(CAMERA_PHASE_PAIR_REJECTED);
        return false;
    }
    memset(s_service_start, 0, sizeof(s_service_start));
    memset(s_service_end, 0, sizeof(s_service_end));
    if (esp_ble_gattc_search_service(s_interface, s_conn, NULL) != ESP_OK ||
        !wait_event(EV_SEARCH_DONE, 0, 10000, &event)) return false;
    if (!s_service_start[0] || !s_service_start[1]) {
        phase(CAMERA_PHASE_GATT_MISMATCH); return false;
    }
    const uint16_t ids[] = {0x72, 0x74, 0x76, 0x91};
    for (unsigned i = 0; i < 4; ++i) {
        unsigned service = i == 3 ? 1 : 0;
        for (unsigned response = 0; response < 2; ++response) {
            esp_gattc_char_elem_t characteristic;
            uint16_t count = 1;
            esp_bt_uuid_t uuid = gp_uuid(ids[i] + response);
            if (esp_ble_gattc_get_char_by_uuid(s_interface, s_conn, s_service_start[service],
                    s_service_end[service], uuid, &characteristic, &count) != ESP_GATT_OK ||
                count != 1 || !(characteristic.properties &
                    (response ? ESP_GATT_CHAR_PROP_BIT_NOTIFY : ESP_GATT_CHAR_PROP_BIT_WRITE))) {
                phase(CAMERA_PHASE_GATT_MISMATCH); return false;
            }
            if (response) s_notify[i] = characteristic.char_handle;
            else s_write[i] = characteristic.char_handle;
        }
        if (esp_ble_gattc_register_for_notify(s_interface, s_address, s_notify[i]) != ESP_OK ||
            !wait_event(EV_NOTIFY_REGISTER, s_notify[i], 3000, &event)) return false;
        esp_gattc_descr_elem_t descriptor;
        uint16_t count = 1;
        esp_bt_uuid_t cccd = {.len = ESP_UUID_LEN_16, .uuid.uuid16 = ESP_GATT_UUID_CHAR_CLIENT_CONFIG};
        uint8_t enable[] = {1, 0};
        if (esp_ble_gattc_get_descr_by_char_handle(s_interface, s_conn, s_notify[i], cccd,
                &descriptor, &count) != ESP_GATT_OK || count != 1 ||
            esp_ble_gattc_write_char_descr(s_interface, s_conn, descriptor.handle, sizeof(enable),
                enable, ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE) != ESP_OK ||
            !wait_event(EV_DESCRIPTOR, descriptor.handle, 3000, &event)) {
            phase(CAMERA_PHASE_SUBSCRIBE_FAILED); return false;
        }
    }
    return true;
}

static bool setup_camera(void)
{
    phase(CAMERA_PHASE_WAITING_STATUS);
    const uint8_t hardware[] = {1, GOPRO_CMD_HARDWARE_INFO};
    bool ready = false;
    for (unsigned attempt = 0; s_connected; ++attempt) {
        if (exchange(0, hardware, 3000) != EXCHANGE_REPLIED) return false;
        if (s_rx[0].data[1] == 0) { ready = true; break; }
        unsigned wait_ms = gopro_hardware_retry_ms(attempt);
        if (!wait_ms) break;
        vTaskDelay(pdMS_TO_TICKS(wait_ms));
    }
    if (!ready) return false;
    bool legacy = gopro_legacy_model(s_rx[0].data, s_rx[0].used);
    /* Open GoPro API version, then third-party client identification. */
    const uint8_t version[] = {1, GOPRO_CMD_API_VERSION};
    const uint8_t identify[] = {1, GOPRO_CMD_IDENTIFY};
    if (exchange(0, version, 3000) != EXCHANGE_REPLIED ||
        !gopro_api_version_supported(s_rx[0].data, s_rx[0].used)) {
        ESP_LOGW(TAG, "Camera did not confirm Open GoPro API 2.0");
        return false;
    }
    exchange_result_t identified = exchange(0, identify, 3000);
    /* Official SDK tolerates cameras that never answer client identification.
     * Only a completed GATT write with no reply qualifies; errors still fail. */
    if (identified == EXCHANGE_FAILED ||
        (identified == EXCHANGE_REPLIED && s_rx[0].data[1] != 0)) return false;
    if (identified == EXCHANGE_NO_REPLY) ESP_LOGI(TAG, "Client identification reply absent; continuing as official SDK does");
    if (exchange(3, gopro_pairing_finish, 3000) != EXCHANGE_REPLIED || s_rx[3].used != 4 ||
        memcmp(s_rx[3].data, (uint8_t[]){0x03, 0x81, 0x08, 0x01}, 4) != 0) return false;
    /* RequestGetCameraCapabilities has an empty protobuf body. A silent
     * legacy camera must still answer the normal status query before READY. */
    bool wide = false;
    if (!legacy) {
        const uint8_t capabilities[] = {2, GOPRO_FEATURE_CAPABILITIES, GOPRO_GET_CAPABILITIES};
        exchange_result_t result = exchange(2, capabilities, 1500);
        if (result == EXCHANGE_FAILED || (result == EXCHANGE_REPLIED &&
            !gopro_parse_capabilities(s_rx[2].data, s_rx[2].used, &wide))) return false;
    }
    const gopro_requests_t *selected = wide ? &gopro_extended : &gopro_legacy;
    if (selected != s_requests) s_all_status = true;
    s_requests = selected;
    s_keepalive = selected->keepalive;
    ESP_LOGI(TAG, "Open GoPro ID width: %u byte(s)", wide ? 2U : 1U);
    return true;
}

static bool poll_status(bool first)
{
    gopro_status_t status;
    const uint8_t *basic = s_requests->basic_status;
    exchange_result_t received = exchange(2, s_all_status ? s_requests->all_status : basic, 3000);
    if (received != EXCHANGE_REPLIED || !gopro_parse_status(s_rx[2].data, s_rx[2].used, &status)) {
        if (!s_all_status) return false;
        s_all_status = false; /* Bounded fallback for oversized / unsupported optional replies. */
        /* Reconnect after an ambiguous exchange so a late status cannot become a new reply. */
        if (received != EXCHANGE_REPLIED) return false;
        if (exchange(2, basic, 3000) != EXCHANGE_REPLIED ||
            !gopro_parse_status(s_rx[2].data, s_rx[2].used, &status)) return false;
    }
    /* Save once per connection after a valid status and before publishing READY.
     * A failed write must not make discovery follow a different camera. */
    bool failed = false;
    if (first) {
        if (!picker_matches(s_address, s_address_type)) return false;
        if (!s_remembered || s_state.profile_save_error) failed = !save_profile();
        s_remembered = true;
    }
    portENTER_CRITICAL(&s_mux);
    if (first) s_state.profile_save_error = failed;
    s_status_tick = xTaskGetTickCount();
    s_state.phase = CAMERA_PHASE_READY;
    s_state.link_connected = true;
    s_state.recording = status.encoding;
    /* A shutter in photo/timelapse mode is not a video recording request. */
    s_state.recording_valid = status.telemetry.recording_valid;
    s_state.saving = !status.encoding && (status.busy || !status.ready);
    s_state.battery_valid = status.battery_valid;
    s_state.snapshot = status.telemetry;
    s_state.snapshot.parameters_valid = status.telemetry.video_mode && s_format_valid &&
        xTaskGetTickCount() - s_format_tick < pdMS_TO_TICKS(5000);
    memcpy(s_state.snapshot.parameters, s_format, sizeof(s_format));
    portEXIT_CRITICAL(&s_mux);
    return true;
}

static void poll_format(void)
{
    if (!s_format_enabled) return;
    /* Read-only query; it cannot change camera presets. Never run during shutter confirmation. */
    exchange_result_t result = exchange(2, s_requests->format, 1000);
    s_format_valid = result == EXCHANGE_REPLIED &&
        gopro_parse_format(s_rx[2].data, s_rx[2].used, s_format);
    s_format_tick = xTaskGetTickCount();
    /* Unknown enum / non-video may become known later; missing responses disable until reconnect. */
    if (result != EXCHANGE_REPLIED) s_format_enabled = false;
}

void gopro_get_state(camera_controller_state_t *state)
{
    if (!state) return;
    portENTER_CRITICAL(&s_mux);
    *state = s_state;
    if (xTaskGetTickCount() - s_status_tick >= pdMS_TO_TICKS(5000)) {
        state->recording_valid = false;
        state->battery_valid = false;
        state->snapshot.valid = false;
    }
    portEXIT_CRITICAL(&s_mux);
}

static void finish_command(int result)
{
    portENTER_CRITICAL(&s_mux);
    s_state.last_command_result = result;
    s_state.command_pending = false;
    portEXIT_CRITICAL(&s_mux);
}

static void worker(void *argument)
{
    (void)argument;
    event_t event;
    if (!wait_event(EV_REGISTER, 0, 5000, &event)) goto failed;
    s_interface = event.interface;
    load_profile();
    if (s_remembered) s_scan.scan_window = s_scan.scan_interval;
    if (esp_ble_gap_set_scan_params(&s_scan) != ESP_OK ||
        !wait_event(EV_SCAN_PARAMS, 0, 5000, &event)) goto failed;
    bool paused = false;
    for (;;) {
        bool discover = atomic_load(&s_pair_requested);
        uint8_t target[7];
        picker_link_t mode = PICK_BLOCKED;
        if (discover || (!paused && (s_remembered || (!management_active() && !picker_used()))))
            mode = picker_link_begin(discover, target);
        if (mode == PICK_BLOCKED) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
        if (discover) {
            atomic_store(&s_pair_requested, false);
            paused = false;
            /* Keep the saved target and bond until the new session reports status. */
            s_remembered = false;
            s_all_status = true;
        }
        bool ready = connect_camera() && (discover || s_remembered || !picker_used()) &&
                     setup_camera() && poll_status(true);
        if (mode == PICK_SELECTED) picker_finish(ready, ready && !s_state.profile_save_error);
        picker_link_end();
        if (ready) {
            s_format_enabled = true; s_format_valid = false;
            s_tags_disabled = false;
            ESP_LOGI(TAG, "Open GoPro session ready; select Video mode for record control");
            TickType_t last_keepalive = xTaskGetTickCount() - pdMS_TO_TICKS(2500);
            while (s_connected && !atomic_load(&s_pair_requested)) {
                gp_request_t request;
                if (xQueueReceive(s_commands, &request, pdMS_TO_TICKS(1000)) == pdTRUE) {
                    bool target = request == GP_START;
                    camera_controller_state_t state;
                    /* A card can be removed after enqueue. Never delay STOP
                     * behind a new storage query or replay a failed START. */
                    if (target && !poll_status(false)) {
                        finish_command(-1);
                        break;
                    }
                    gopro_get_state(&state);
                    if (request == GP_HILIGHT) {
                        /* Never change shutter feedback or replay tags after reconnect. */
                        if (!s_tags_disabled && state.recording_valid && state.recording && !state.saving &&
                            !state.command_pending && state.phase == CAMERA_PHASE_READY) {
                            const uint8_t tag[] = {1, GOPRO_CMD_HILIGHT};
                            exchange_result_t reply = exchange(0, tag, 1000);
                            if (reply == EXCHANGE_FAILED) break;
                            /* A lost tag ACK must not disconnect the camera before STOP.
                             * Ignore any late 0x18 and do not send more tags this session. */
                            if (reply == EXCHANGE_NO_REPLY) {
                                s_tags_disabled = true;
                                ESP_LOGW(TAG, "HiLight unconfirmed; tags disabled until reconnect");
                            } else if (s_rx[0].data[1]) ESP_LOGW(TAG, "HiLight rejected: %u", s_rx[0].data[1]);
                        }
                    } else if (!state.recording_valid || state.saving || state.phase != CAMERA_PHASE_READY ||
                               (target && !state.recording && camera_start_blocked(CAMERA_PROTOCOL_GOPRO, &state.snapshot))) {
                        finish_command(-1);
                    } else if (target == state.recording) {
                        finish_command(0);
                    } else {
                        uint8_t shutter[] = {3, GOPRO_CMD_SHUTTER, 1, target ? 1 : 0};
                        portENTER_CRITICAL(&s_mux);
                        s_state.recording_valid = false;
                        portEXIT_CRITICAL(&s_mux);
                        bool received = exchange(0, shutter, 3000) == EXCHANGE_REPLIED;
                        int result = received ? s_rx[0].data[1] : -3;
                        /* ACK never changes recording. Only a subsequent query can do so. */
                        if (!received || !poll_status(false)) {
                            phase(CAMERA_PHASE_RECONNECTING);
                            finish_command(result ? result : -3);
                            break;
                        }
                        /* Wait for the requested state, never resend the shutter. */
                        TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(5000);
                        bool confirmed = result != 0;
                        while (!confirmed && s_connected) {
                            gopro_get_state(&state);
                            if (state.recording_valid && state.recording == target) {
                                confirmed = true;
                                break;
                            }
                            if ((int32_t)(deadline - xTaskGetTickCount()) <= 0) break;
                            if (!keepalive()) break;
                            last_keepalive = xTaskGetTickCount();
                            vTaskDelay(pdMS_TO_TICKS(1000));
                            if (!poll_status(false)) break;
                        }
                        finish_command(confirmed ? result : -3);
                        if (!confirmed) break;
                    }
                }
                if (atomic_load(&s_pair_requested)) break;
                if (xTaskGetTickCount() - last_keepalive >= pdMS_TO_TICKS(2500)) {
                    if (!keepalive()) break;
                    last_keepalive = xTaskGetTickCount();
                }
                poll_format();
                if (!poll_status(false)) break;
            }
        }
        disconnect_camera();
        if (discover && !ready) {
            load_profile();
            paused = !s_remembered;
        }
        xQueueReset(s_commands);
        portENTER_CRITICAL(&s_mux);
        if (s_state.command_pending) s_state.last_command_result = -1;
        s_state.command_pending = false;
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGW(TAG, "Session unavailable; retrying camera discovery");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
failed:
    picker_unavailable();
    phase(CAMERA_PHASE_SCAN_FAILED);
    ESP_LOGE(TAG, "BLE initialization failed");
    vTaskDelete(NULL);
}

esp_err_t gopro_init(bool auto_wake)
{
    s_auto_wake = auto_wake;
    s_state = (camera_controller_state_t) {
        .protocol = CAMERA_PROTOCOL_GOPRO, .phase = CAMERA_PHASE_INITIALIZING,
    };
    s_events = xQueueCreate(24, sizeof(event_t));
    s_commands = xQueueCreate(1, sizeof(gp_request_t));
    if (!s_events || !s_commands) return ESP_ERR_NO_MEM;
    esp_err_t result = nvs_flash_init();
    if (result != ESP_OK) return result;
    esp_bt_controller_config_t config = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    if ((result = esp_bt_controller_init(&config)) != ESP_OK ||
        (result = esp_bt_controller_enable(ESP_BT_MODE_BLE)) != ESP_OK ||
        (result = esp_bluedroid_init()) != ESP_OK ||
        (result = esp_bluedroid_enable()) != ESP_OK ||
        (result = esp_ble_gap_register_callback(gap_callback)) != ESP_OK ||
        (result = esp_ble_gattc_register_callback(gatt_callback)) != ESP_OK) return result;
    uint8_t auth = ESP_LE_AUTH_BOND, io = ESP_IO_CAP_NONE, key_size = 16;
    uint8_t keys = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    if ((result = esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth, 1)) != ESP_OK ||
        (result = esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &io, 1)) != ESP_OK ||
        (result = esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, 1)) != ESP_OK ||
        (result = esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &keys, 1)) != ESP_OK ||
        (result = esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &keys, 1)) != ESP_OK) return result;
    return esp_ble_gattc_app_register(1);
}

void gopro_start(void)
{
    if (!s_worker && xTaskCreate(worker, "gopro", 6144, NULL, 5, &s_worker) != pdPASS) {
        picker_unavailable();
        phase(CAMERA_PHASE_SCAN_FAILED);
    }
}

esp_err_t gopro_request_recording(bool recording)
{
    portENTER_CRITICAL(&s_mux);
    bool allowed = s_worker && s_state.phase == CAMERA_PHASE_READY && s_state.recording_valid &&
        !s_state.saving && !s_state.command_pending &&
        (!recording || s_state.recording || !camera_start_blocked(CAMERA_PROTOCOL_GOPRO, &s_state.snapshot)) &&
        xTaskGetTickCount() - s_status_tick < pdMS_TO_TICKS(5000);
    if (allowed) s_state.command_pending = true;
    portEXIT_CRITICAL(&s_mux);
    if (!allowed) return ESP_ERR_INVALID_STATE;
    /* The only replaceable queued work is a tag. Shutter requests are serialized. */
    gp_request_t request = recording ? GP_START : GP_STOP;
    if (xQueueOverwrite(s_commands, &request) != pdTRUE) {
        finish_command(-1);
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t gopro_request_hilight(void)
{
    camera_controller_state_t state;
    gopro_get_state(&state);
    if (!s_worker || s_tags_disabled || state.phase != CAMERA_PHASE_READY || !state.recording_valid ||
        !state.recording || state.saving || state.command_pending) return ESP_ERR_INVALID_STATE;
    gp_request_t request = GP_HILIGHT;
    return xQueueSend(s_commands, &request, 0) == pdTRUE ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void gopro_request_pairing(void)
{
    phase(CAMERA_PHASE_SCANNING);
    atomic_store(&s_pair_requested, true);
}
