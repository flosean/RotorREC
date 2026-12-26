/* Osmo Nano, legacy DUML over BLE. Only a live 02/80 camera push can
 * authorize a shutter command. See docs/osmo-nano.md for wire references. */
#ifndef RR_NANO_HOST_TEST
#include "ble.h"
#include "connect_logic.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "management/management.h"
#include "nvs.h"
#endif
#include "dji_nano.h"
#include "camera_picker.h"
#include "dji_duml.h"
#include <stdio.h>
#include <string.h>

#define TAG "DJI_NANO"
#define NANO_NS "dji_nano"
#define STATUS_MS 4000U
#define COMMAND_MS 8000U

/* BLE notifications and the controller share this small snapshot. All writes,
 * flash access and reconnect work run on one worker, outside the critical section. */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
typedef struct {
    uint16_t seq, cmd;
    uint8_t dst, size, payload[64];
} nano_reply_t;
static struct {
    camera_controller_state_t state;
    uint32_t status_ms, battery_ms, sent_ms;
    bool approved, approval_required, reply_approval;
    bool queued, target, saving_profile;
    uint16_t pair_seq, approval_seq, record_seq;
    nano_reply_t replies[4];
    unsigned reply_count;
} s;
static bool s_pair_requested;
static uint8_t s_profile[7], s_identifier[16];
static bool s_saved;
static uint16_t s_seq;
static duml_rx_t s_rx;
static uint32_t s_rx_ms;

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static bool connected(void)
{
    return s_ble_profile.connection_status.is_connected && connect_logic_get_state() == BLE_CONNECTED;
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t *p) { return le16(p) | ((uint32_t)le16(p + 2) << 16); }

static const char *mode_name(uint8_t mode)
{
    switch (mode) {
    case 0: return "SLOWMO";
    case 1: return "VIDEO";
    case 2: return "TIMELAPSE";
    case 5: return "PHOTO";
    case 10: return "HYPERLAPSE";
    case 40: return "SUPERNIGHT";
    default: return "UNKNOWN";
    }
}

static const char *resolution(uint8_t code)
{
    switch (code) {
    case 10: return "1080P";
    case 12: return "1440P 4:3";
    case 16: return "4K";
    case 45: return "2.7K";
    case 66: return "1080P 9:16";
    case 67: return "2.7K 9:16";
    case 95: return "2.7K 4:3";
    case 103: return "4K 4:3";
    case 109: return "4K 9:16";
    default: return NULL;
    }
}

/* Parameter notifications contain the setting name, then six reserved bytes,
 * a little-endian size and the value. Ignore unrelated/unknown items. */
static bool video_format(const uint8_t *p, size_t n, char text[21])
{
    const size_t pos = 15 + sizeof("cam_video_param_v2") - 1 + 6;
    static const uint8_t fps[] = {0,24,25,30,48,50,60,120,240,0,100,96};
    if (n < pos + 4 || p[0] != 2 || p[1] != 6 ||
        le16(p + pos) < 2 || le16(p + pos) > n - pos - 2) return false;
    const char *res = resolution(p[pos + 2]);
    uint8_t index = p[pos + 3];
    if (!res || index >= sizeof(fps) || !fps[index]) return false;
    snprintf(text, 21, "%s %uFPS", res, (unsigned)fps[index]);
    return true;
}

static void finish(int result)
{
    s.state.last_command_result = result;
    s.state.command_pending = s.queued = false;
}

static void camera_status(const uint8_t *p, uint32_t now)
{
    camera_controller_state_t *c = &s.state;
    camera_snapshot_t *v = &c->snapshot;
    c->phase = CAMERA_PHASE_READY;
    s.status_ms = now;
    v->valid = v->mode_valid = true;
    /* The broad video class also includes slow motion. Only normal video
     * with a matching specific mode is enabled in this adapter. */
    bool playback = (p[3] & 0x40) != 0;
    v->video_mode = !playback && p[4] == 1 && p[57] == 1;
    strcpy(v->mode, playback ? "PLAYBACK" : p[4] > 1 ? "OTHER" : mode_name(p[57]));
    const uint8_t bits = p[0] & 0xc0;
    c->saving = bits == 0xc0 || bits == 0x40;
    c->recording = v->recording = v->video_mode && bits == 0x80;
    c->recording_valid = v->recording_valid = v->video_mode && (p[0] & 1) && !c->saving;
    /* Keep the adjacent bytes for ground diagnostics only. */
    memcpy(v->nano_time_bytes, p + 17, 4);
    memcpy(v->nano_time_bytes + 4, p + 29, 4);
    v->record_time = le16(p + 29);
    v->record_time_valid = c->recording_valid && c->recording && v->record_time != UINT16_MAX;
    uint32_t total = le32(p + 5);
    v->remain_capacity = le32(p + 9);
    v->remain_capacity_valid = total != UINT32_MAX && v->remain_capacity <= total;
    v->storage_valid = total && v->remain_capacity_valid;
    v->storage = v->storage_valid && !v->remain_capacity ? 1 : 0;
    v->remain_time = le16(p + 17);
    v->remain_time_valid = v->video_mode && v->remain_time != UINT16_MAX;
    if (c->command_pending && !s.queued && c->recording_valid && c->recording == s.target)
        finish(0);
}

static void handle_frame(const uint8_t *data, size_t length)
{
    duml_frame_t f;
    if (!duml_parse(data, length, &f) || data[5] != 2) return;
    const uint8_t *p = f.payload;
    size_t n = f.payload_length;
    uint8_t src = data[4];
    uint16_t cmd = (uint16_t)((f.command_set << 8) | f.command_id);
    bool push = f.flags == 0;
    uint32_t now = now_ms();
    char format[21] = {0};
    bool config = cmd == 0x0099 && src == 0x28 && push && n >= 33 &&
        le16(p + 13) == 18 && !memcmp(p + 15, "cam_video_param_v2", 18);
    bool formatted = config && video_format(p, n, format);
    portENTER_CRITICAL(&s_mux);
    if (s.state.phase == CAMERA_PHASE_VERIFYING && src == 7 &&
        cmd == 0x0745 && f.flags == 0xc0 && f.sequence == s.pair_seq && n >= 2) {
        if (!p[0] && p[1] == 1) s.approved = true;
        else if (!p[0] && p[1] == 2) s.approval_required = true;
        else s.state.phase = CAMERA_PHASE_PAIR_REJECTED;
    } else if (src == 7 && cmd == 0x0746 && f.flags == 0x40 && n &&
               s.approval_required && s.state.phase == CAMERA_PHASE_VERIFYING) {
        if (p[0] == 1) {
            s.reply_approval = true;
            s.approval_seq = f.sequence;
        } else s.state.phase = CAMERA_PHASE_PAIR_REJECTED;
    } else if ((cmd == 0x0081 || cmd == 0x0074) && f.flags == 0x40 &&
               s.reply_count < 4 && (cmd == 0x0081 || n <= sizeof(s.replies[0].payload))) {
        /* Several requests can share a BLE notification. Preserve their order. */
        nano_reply_t *reply = &s.replies[s.reply_count++];
        reply->dst = src;
        reply->seq = f.sequence;
        reply->cmd = cmd;
        if (cmd == 0x0081) {
            static const uint8_t identity[64] = {[1]='A',[2]='P',[3]='P',[34]=2,[42]=2,[43]=8};
            reply->size = sizeof(identity);
            memcpy(reply->payload, identity, sizeof(identity));
        } else {
            reply->size = (uint8_t)n;
            memcpy(reply->payload, p, n);
        }
    } else if (s.approved) {
        if (cmd == 0x0280 && (src & 31) == 1 && push) {
            /* A short or disconnected status cannot extend a previous READY. */
            if (n >= 58 && (p[0] & 1)) camera_status(p, now);
            else {
                s.state.recording_valid = s.state.snapshot.recording_valid = false;
                s.state.phase = CAMERA_PHASE_WAITING_STATUS;
            }
        } else if (cmd == 0x0202 && src == 1 && f.flags == 0xc0 && n &&
                   s.state.command_pending && !s.queued && s.record_seq == f.sequence) {
            if (p[0]) finish(-(int)p[0]); /* Success still needs a fresh push. */
        } else if (cmd == 0x0d02 && src == 5 && push && n >= 21 && p[20] <= 100) {
            s.state.snapshot.battery = p[20];
            s.state.battery_valid = true;
            s.battery_ms = now;
        } else if (config) {
            s.state.snapshot.parameters_valid = formatted;
            memcpy(s.state.snapshot.parameters, format, sizeof(format));
        }
    }
    if (s.approved && s.state.phase == CAMERA_PHASE_VERIFYING)
        s.state.phase = CAMERA_PHASE_WAITING_STATUS;
    portEXIT_CRITICAL(&s_mux);
}

static void notify(const uint8_t *data, size_t length)
{
    uint32_t now = now_ms();
    if (now - s_rx_ms >= 1000) s_rx.used = 0;
    s_rx_ms = now;
    duml_rx_feed(&s_rx, data, length, handle_frame);
}

static void reset_session(camera_phase_t phase)
{
    portENTER_CRITICAL(&s_mux);
    memset(&s, 0, sizeof(s));
    s.state.protocol = CAMERA_PROTOCOL_DJI_NANO;
    s.state.phase = phase;
    portEXIT_CRITICAL(&s_mux);
}

static bool can_record(bool start, uint32_t now)
{
    return s.state.phase == CAMERA_PHASE_READY && now - s.status_ms < STATUS_MS &&
        !s_pair_requested && !s.saving_profile && s.state.recording_valid && !s.state.saving &&
        (!start || !camera_start_blocked(CAMERA_PROTOCOL_DJI_NANO, &s.state.snapshot));
}

esp_err_t dji_nano_request_recording(bool start)
{
    if (!connected()) return ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&s_mux);
    bool ok = !s.state.command_pending && can_record(start, now_ms());
    if (ok && s.state.recording != start) {
        s.target = start;
        s.state.last_command_result = 0;
        s.state.command_pending = s.queued = true;
    }
    portEXIT_CRITICAL(&s_mux);
    return ok ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void dji_nano_get_state(camera_controller_state_t *state)
{
    portENTER_CRITICAL(&s_mux);
    *state = s.state;
    uint32_t now = now_ms();
    bool stale = now - s.status_ms >= STATUS_MS;
    state->battery_valid &= now - s.battery_ms < 10000;
    /* The subscription may only push on setting changes. Lifetime is one link. */
    state->snapshot.parameters_valid &= state->snapshot.video_mode;
    state->command_pending |= s_pair_requested || (s.saving_profile && state->phase == CAMERA_PHASE_READY);
    portEXIT_CRITICAL(&s_mux);
    state->link_connected = s_ble_profile.connection_status.is_connected;
    if (state->phase == CAMERA_PHASE_READY && (!connected() || stale))
        state->phase = connected() ? CAMERA_PHASE_WAITING_STATUS : CAMERA_PHASE_RECONNECTING;
    if (state->phase != CAMERA_PHASE_READY) {
        state->snapshot = (camera_snapshot_t){0};
        state->battery_valid = state->recording_valid = state->recording = state->saving = false;
    }
    ble_diagnostics_t d;
    ble_get_diagnostics(&d);
    state->rssi = d.rssi;
}

void dji_nano_request_pairing(void)
{
    portENTER_CRITICAL(&s_mux);
    s_pair_requested = true;
    portEXIT_CRITICAL(&s_mux);
}

static bool send_frame(uint8_t dst, uint16_t seq, uint8_t flags, uint16_t cmd,
                       const uint8_t *payload, size_t size)
{
    uint8_t bytes[80];
    size_t n = duml_build(bytes, sizeof(bytes), 2, dst, seq, flags, (uint8_t)(cmd >> 8),
                          (uint8_t)cmd, payload, size);
    return n && connected() && ble_write_without_response(s_ble_profile.conn_id,
        s_ble_profile.write_char_handle, bytes, n) == ESP_OK;
}

static bool open_session(void)
{
    static const uint8_t trigger[] = {1,0}, open[] = {4,0};
    static const char hex[] = "0123456789abcdef";
    uint8_t pair[38] = {32};
    for (unsigned i = 0; i < sizeof(s_identifier); ++i) {
        pair[1 + i*2] = hex[s_identifier[i] >> 4];
        pair[2 + i*2] = hex[s_identifier[i] & 15];
    }
    uint16_t code = (uint16_t)(1000 + esp_random() % 9000);
    pair[33] = 4;
    for (unsigned i = 0, divisor = 1000; i < 4; ++i, divisor /= 10)
        pair[34+i] = (uint8_t)('0' + (code / divisor) % 10);
    s_rx.used = 0;
    ble_set_notify_callback(notify);
    if (!connected() || ble_write_with_response(s_ble_profile.conn_id,
        s_ble_profile.notify_char_handle, trigger, sizeof(trigger)) != ESP_OK) return false;
    vTaskDelay(pdMS_TO_TICKS(200));
    if (!send_frame(0xf0, ++s_seq, 0x40, 0x002b, open, sizeof(open))) return false;
    vTaskDelay(pdMS_TO_TICKS(120));
    portENTER_CRITICAL(&s_mux);
    s.state.pairing_code = code;
    s.state.phase = CAMERA_PHASE_VERIFYING;
    s.pair_seq = ++s_seq;
    portEXIT_CRITICAL(&s_mux);
    return send_frame(7, s_seq, 0x40, 0x0745, pair, sizeof(pair));
}

/* One FFF5 write per step. Approval and identity replies echo the request's
 * sequence. Explicit shutter commands take priority over optional metadata. */
static bool service(uint32_t now, uint32_t *ping_ms, unsigned *setup)
{
    static const uint8_t ping[] = {1,1}, info[] = {'1','1',0,0,0};
    static const uint8_t subscribe[] = {
        2,2,0,0, 1,0,0,0, 0,0,0, 24,0, 18,0,
        'c','a','m','_','v','i','d','e','o','_','p','a','r','a','m','_','v','2', 0,0,0,0
    };
    uint16_t seq;
    portENTER_CRITICAL(&s_mux);
    if (s.reply_approval) {
        seq = s.approval_seq;
        s.reply_approval = false;
        portEXIT_CRITICAL(&s_mux);
        const uint8_t yes = 1;
        if (!send_frame(7, seq, 0xc0, 0x0746, &yes, 1)) return false;
        portENTER_CRITICAL(&s_mux);
        if (s.state.phase == CAMERA_PHASE_VERIFYING) {
            s.approved = true;
            s.state.phase = CAMERA_PHASE_WAITING_STATUS;
        }
        portEXIT_CRITICAL(&s_mux);
        return true;
    }
    if (s.reply_count) {
        nano_reply_t reply = s.replies[0];
        memmove(s.replies, s.replies + 1, --s.reply_count * sizeof(reply));
        portEXIT_CRITICAL(&s_mux);
        return send_frame(reply.dst, reply.seq, 0xc0, reply.cmd, reply.payload, reply.size);
    }
    if (s.queued) {
        bool allowed = can_record(s.target, now_ms());
        if (!allowed || s.state.recording == s.target) {
            finish(allowed ? 0 : -1);
        } else {
            uint8_t target = s.target ? 1 : 0;
            s.queued = false;
            s.sent_ms = now;
            s.record_seq = seq = ++s_seq;
            portEXIT_CRITICAL(&s_mux);
            if (send_frame(1, seq, 0x40, 0x0202, &target, 1)) return true;
            portENTER_CRITICAL(&s_mux);
            finish(-2);
            portEXIT_CRITICAL(&s_mux);
            return false;
        }
    }
    if (s.state.command_pending && now - s.sent_ms >= COMMAND_MS) finish(-3);
    bool setup_allowed = s.approved && !s.state.command_pending;
    portEXIT_CRITICAL(&s_mux);
    if (now - *ping_ms >= 1000) {
        *ping_ms = now;
        return send_frame(0xf0, ++s_seq, 0x40, 0x002b, ping, sizeof(ping));
    }
    if (setup_allowed && *setup < 2) {
        if ((*setup)++ == 0) return send_frame(0x88, ++s_seq, 0x40, 0x0032, info, sizeof(info));
        return send_frame(0x28, ++s_seq, 0x40, 0x0099, subscribe, sizeof(subscribe));
    }
    return true;
}

static bool save_target(void)
{
    uint8_t target[7];
    ble_diagnostics_t d;
    ble_get_diagnostics(&d);
    memcpy(target, s_ble_profile.remote_bda, 6);
    target[6] = d.address_type;
    if (!picker_matches(target, target[6])) return false;
    if (s_saved && !memcmp(s_profile, target, sizeof(target))) return true;
    nvs_handle_t h;
    if (nvs_open(NANO_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_blob(h, "target", target, sizeof(target));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) return false;
    memcpy(s_profile, target, sizeof(target));
    s_saved = true;
    return true;
}

static camera_phase_t run_session(bool *profile_error, bool *targeted)
{
    portENTER_CRITICAL(&s_mux);
    s.saving_profile = true;
    portEXIT_CRITICAL(&s_mux);
    if (!open_session()) return CAMERA_PHASE_SUBSCRIBE_FAILED;
    uint32_t start = now_ms(), ping = start - 1000, last_status = start;
    unsigned setup = 0;
    bool saved = false;
    while (connected()) {
        vTaskDelay(pdMS_TO_TICKS(120));
        portENTER_CRITICAL(&s_mux);
        camera_phase_t phase = s.state.phase;
        bool retry = s_pair_requested;
        bool awaiting = s.approval_required && !s.approved;
        if (phase == CAMERA_PHASE_READY) last_status = s.status_ms;
        else if (phase == CAMERA_PHASE_VERIFYING) last_status = now_ms();
        portEXIT_CRITICAL(&s_mux);
        if (!connected() || retry) break;
        uint32_t now = now_ms();
        if (phase == CAMERA_PHASE_PAIR_REJECTED ||
            (phase == CAMERA_PHASE_VERIFYING && now - start >= (awaiting ? 30000U : 8000U)))
            return CAMERA_PHASE_PAIR_REJECTED;
        if (now - last_status >= 10000) return CAMERA_PHASE_SUBSCRIBE_FAILED;
        if (!saved && phase == CAMERA_PHASE_READY) {
            if (!save_target()) {
                ESP_LOGE(TAG, "Cannot persist Nano target");
                *profile_error = true;
                return CAMERA_PHASE_PAIR_REJECTED;
            }
            saved = true;
            if (*targeted) {
                picker_finish(true, true);
                *targeted = false;
            }
            portENTER_CRITICAL(&s_mux);
            s.saving_profile = false;
            portEXIT_CRITICAL(&s_mux);
        }
        if (!service(now_ms(), &ping, &setup)) break;
    }
    return CAMERA_PHASE_RECONNECTING;
}

static void worker(void *unused)
{
    (void)unused;
    bool paused = false;
    for (;;) {
        portENTER_CRITICAL(&s_mux);
        bool discover = s_pair_requested;
        s_pair_requested = false;
        portEXIT_CRITICAL(&s_mux);
        if (discover) paused = false;
        else if (paused || management_active() || (!s_saved && picker_used())) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        uint8_t target[7];
        picker_link_t mode = picker_link_begin(discover, target);
        if (mode == PICK_BLOCKED) {
            if (discover) dji_nano_request_pairing();
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        bool targeted = mode == PICK_SELECTED;
        bool remembered = s_saved && !discover;
        reset_session(remembered ? CAMERA_PHASE_RECONNECTING : CAMERA_PHASE_SCANNING);
        if (targeted) ble_set_reconnect_target(target, target[6]);
        else if (remembered) ble_set_reconnect_target(s_profile, s_profile[6]);
        camera_phase_t end = CAMERA_PHASE_SCAN_FAILED;
        bool profile_error = false;
        bool linked = connect_logic_ble_connect(remembered || targeted) == 0;
        picker_link_end();
        if (linked) {
            if ((discover || remembered || !picker_used()) &&
                (!remembered || !memcmp(s_profile, s_ble_profile.remote_bda, 6)) &&
                (!targeted || !memcmp(target, s_ble_profile.remote_bda, 6)))
                end = run_session(&profile_error, &targeted);
            ble_set_notify_callback(NULL);
        }
        if (targeted) picker_finish(profile_error, false);
        reset_session(end);
        if (profile_error) {
            portENTER_CRITICAL(&s_mux);
            s.state.profile_save_error = true;
            portEXIT_CRITICAL(&s_mux);
        }
        if (s_ble_profile.connection_status.is_connected) connect_logic_ble_disconnect();
        paused = end == CAMERA_PHASE_PAIR_REJECTED || (discover && end == CAMERA_PHASE_SCAN_FAILED);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

esp_err_t dji_nano_init(void)
{
    reset_session(CAMERA_PHASE_INITIALIZING);
    ble_select_nano(true);
    if (connect_logic_ble_init() != 0) return ESP_FAIL;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NANO_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    size_t n = sizeof(s_identifier);
    err = nvs_get_blob(h, "id", s_identifier, &n);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        esp_fill_random(s_identifier, sizeof(s_identifier));
        err = nvs_set_blob(h, "id", s_identifier, sizeof(s_identifier));
        if (err == ESP_OK) err = nvs_commit(h);
    } else if (err == ESP_OK && n != sizeof(s_identifier)) err = ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) {
        n = sizeof(s_profile);
        err = nvs_get_blob(h, "target", s_profile, &n);
        s_saved = err == ESP_OK && n == sizeof(s_profile) && s_profile[6] <= BLE_ADDR_TYPE_RANDOM;
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        else if (err == ESP_OK && !s_saved) err = ESP_ERR_INVALID_STATE;
    }
    nvs_close(h);
    return err;
}

void dji_nano_start(void)
{
    if (xTaskCreate(worker, "nano_ble", 6144, NULL, 5, NULL) != pdPASS) {
        picker_unavailable();
        reset_session(CAMERA_PHASE_SCAN_FAILED);
    }
}
