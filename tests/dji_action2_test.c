#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#define RR_CONTROLLER_HOST_TEST
#define RR_ACTION2_HOST_TEST
#include "camera_controller_test_platform.h"
#include "camera/dji/dji_action2_status.h"

#define ESP_ERR_INVALID_SIZE 0x104
#undef ESP_LOGI
static void ESP_LOGI(const char *tag, const char *format, ...) { (void)tag; (void)format; }
#define esp_err_to_name(err) "mock"
#define ESP_LOG_BUFFER_HEX_LEVEL(...) ((void)0)
controller_ble_profile_t s_ble_profile = {.conn_id = 4, .notify_char_handle = 10,
    .write_char_handle = 20, .remote_bda = {1,2,3,4,5,6}};
static void (*notify)(const uint8_t *, size_t);
static void (*disconnect_cb)(void), (*worker)(void *);
static uint32_t tick = UINT32_MAX - 1000;
static unsigned cycles, starts, stops, switches, sessions;
static uint16_t pair_seq, mode_seq, record_seq;
static uint8_t camera_mode, status, after_switch;
static bool reject_write, fail_commit;
static enum { SPACE_OK, SPACE_FULL, SPACE_FAILED, SPACE_SILENT, SPACE_INVALID } space_result;
static unsigned space_reads;
static bool simulate_boot;
static uint8_t staged[7], persisted[7];
static unsigned profile_writes;
static uint8_t switched_mode;
static enum { MODE_OK, MODE_WRITE_FAILED, MODE_REJECTED } mode_error;
static jmp_buf pause_worker;

TickType_t xTaskGetTickCount(void) { return tick; }
int64_t esp_timer_get_time(void) { return (int64_t)tick * 1000; }
connect_state_t connect_logic_get_state(void) { return BLE_CONNECTED; }
int connect_logic_ble_disconnect(void) { disconnect_cb(); return 0; }
void ble_get_diagnostics(ble_diagnostics_t *d) { *d = (ble_diagnostics_t){.address_type=1, .rssi=-60}; }
void ble_set_reconnect_target(const uint8_t *p, uint8_t type) {
    assert((!memcmp(p, s_ble_profile.remote_bda, 6) && type == 1) ||
           (simulate_boot && p[0] == 99 && type == 0));
}
static void ble_set_notify_callback(void (*cb)(const uint8_t *, size_t)) { notify = cb; }
static void ble_set_state_callback(void (*cb)(void)) { disconnect_cb = cb; }
static int ble_read(uint16_t conn, uint16_t h) { assert(conn == 4 && (h == 10 || h == 20)); return ESP_OK; }
static int ble_register_notify(uint16_t conn, uint16_t h) { assert(conn == 4 && h == 20); return ESP_OK; }
static int ble_write_with_response(uint16_t conn, uint16_t h, const uint8_t *p, size_t n) {
    assert(conn == 4 && h == 10 && n == 2 && p[0] == 1 && p[1] == 0);
    return ESP_OK;
}
int nvs_open(const char *name, int access, nvs_handle_t *h) {
    assert(!strcmp(name, "camlink")); *h = 1;
    return access == NVS_READWRITE || simulate_boot ? ESP_OK : ESP_FAIL;
}
void nvs_close(nvs_handle_t h) { assert(h == 1); }
int nvs_commit(nvs_handle_t h) {
    assert(h == 1);
    if (fail_commit) return ESP_FAIL;
    memcpy(persisted, staged, 7);
    return ESP_OK;
}
int nvs_set_blob(nvs_handle_t h, const char *key, const void *p, size_t n) {
    assert(h == 1 && !strcmp(key, "a2_target") && n == 7 && !memcmp(p, s_ble_profile.remote_bda, 6));
    assert(((const uint8_t *)p)[6] == 1);
    ++profile_writes;
    memcpy(staged, p, 7);
    return ESP_OK;
}
int nvs_get_blob(nvs_handle_t h, const char *key, void *p, size_t *n) {
    assert(h == 1);
    if (!strcmp(key, "a2_target") && persisted[0] && *n == 7) {
        memcpy(p, persisted, 7);
        return ESP_OK;
    }
    if (!strcmp(key, "a2_mac") && *n == 6) {
        memset(p, 99, 6);
        return ESP_OK;
    }
    return ESP_FAIL;
}
static int nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *p) {
    assert(h == 1 && !strcmp(key, "a2_type"));
    *p = 0;
    return ESP_OK;
}
BaseType_t xTaskCreate(void (*task)(void *), const char *name, unsigned stack, void *arg,
                       unsigned priority, TaskHandle_t *handle) {
    (void)stack; (void)priority;
    assert(!strcmp(name, "action2_keepalive") && !arg);
    *handle = &cycles;
    worker = task;
    return pdPASS;
}
void vTaskDelete(TaskHandle_t task) { assert(!task); }

/* All input goes through the installed BLE callback, including fragmented frames. */
static void reply(uint8_t src, uint8_t dest, uint16_t seq, uint16_t cmd, const uint8_t *p, size_t n)
{
    uint8_t frame[64];
    size_t len = duml_build(frame, sizeof(frame), src, dest, seq, 0xc0, (uint8_t)(cmd >> 8), (uint8_t)cmd, p, n);
    assert(len && notify);
    notify(frame, 7); notify(frame + 7, len - 7);
}
static void push_status(uint8_t raw) {
    const uint8_t data[6] = {0, raw};
    reply(1, 0x53, 9, 0x0270, data, sizeof(data));
}
static bool delay_identity, identity_pending;
static uint16_t identity_seq;
static const uint8_t identity[] = {0, 0xff, 0x55, 0x53, 0};
void vTaskDelay(TickType_t ms)
{
    tick += ms;
    if (identity_pending) {
        identity_pending = false;
        reply(7, 2, identity_seq, 0x0719, identity, sizeof(identity));
    }
    if (ms == 250 && after_switch) push_status(after_switch);
    if (ms == 500 && --cycles == 0) longjmp(pause_worker, 1);
}
static int ble_write_without_response(uint16_t conn, uint16_t h, const uint8_t *p, size_t n)
{
    duml_frame_t f = {0};
    assert(conn == 4 && h == 20 && duml_parse(p, n, &f));
    unsigned cmd = ((unsigned)f.command_set << 8) | f.command_id;
    if (cmd == 0x0719) {
        assert(p[4] == 2 && p[5] == 7);
        if (delay_identity) {
            identity_pending = true;
            identity_seq = f.sequence;
        } else reply(7, 2, f.sequence, 0x0719, identity, sizeof(identity));
        return ESP_OK;
    }
    assert(p[4] == 0x53);
    if (f.command_set == 2) assert(p[5] == 1);
    switch (cmd) {
    case 0x0745: ++sessions; pair_seq = f.sequence; break;
    case 0x002b: case 0: break;
    case 0x0270:
        assert(f.flags == 0x20 && f.payload_length == 1 && *f.payload == 1);
        if (status) push_status(status);
        break;
    case 0x02eb: {
        assert(f.flags == 0x20 && f.payload_length == 13 && f.payload[0] == 6);
        mode_seq = f.sequence;
        if (mode_error == MODE_WRITE_FAILED) return ESP_FAIL;
        if (mode_error == MODE_REJECTED) {
            const uint8_t error = 0xe0;
            reply(1, 0x53, f.sequence, 0x02eb, &error, 1);
            break;
        }
        const uint8_t data[10] = {[9] = camera_mode};
        if (camera_mode) reply(1, 0x53, f.sequence, 0x02eb, data, sizeof(data));
        break;
    }
    case 0x0219: {
        const uint8_t data[] = {0, 0x41, 6};
        assert(f.flags == 0x20 && f.payload_length == 1 && *f.payload == 1);
        reply(1, 0x53, f.sequence, 0x0219, data, sizeof(data));
        break;
    }
    case 0x0271: {
        uint8_t data[18] = {[3]=0xfa, [6]=0xe0, [7]=0x2e, [14]=0xd2, [15]=4};
        assert(f.flags == 0x20 && !f.payload_length);
        ++space_reads;
        if (space_result == SPACE_FULL) data[6] = data[7] = 0;
        if (space_result == SPACE_FAILED) return ESP_FAIL;
        if (space_result == SPACE_SILENT) break;
        if (space_result == SPACE_INVALID) data[7] = 0xff;
        reply(1, 0x53, f.sequence, 0x0271, data, sizeof(data));
        break;
    }
    case 0x0d02: {
        const uint8_t data[22] = {[2]=0x1b, [3]=0x10, [6]=0x99, 0xfd, 0xff, 0xff, [18]=0xfb, 0xff, [21]=87};
        assert(p[5] == 5 && f.payload_length == 4);
        reply(5, 0x53, f.sequence, 0x0d02, data, sizeof(data));
        break;
    }
    case 0x02e1:
        assert(f.flags == 0x40 && f.payload_length == 1 && *f.payload == A2_VIDEO);
        ++switches;
        if (reject_write) return ESP_FAIL;
        camera_mode = switched_mode;
        break;
    case 0x0202:
        assert(f.flags == 0x40 && f.payload_length == 1 && *f.payload <= 1);
        record_seq = f.sequence;
        if (*f.payload) ++starts; else ++stops;
        break;
    default: assert(0);
    }
    return ESP_OK;
}

#include "camera/dji/dji_action2.c"

static dji_action2_state_t state(void) {
    dji_action2_state_t c;
    dji_action2_get_state(&c);
    return c;
}
static void run_worker(unsigned count)
{
    cycles = count;
    if (!setjmp(pause_worker)) worker(NULL);
    assert(cycles == 0);
}

static void storage_limits(void)
{
    action2_status_t info = {.has_mode = true, .mode = A2_VIDEO};
    camera_snapshot_t v;
    /* Independent 02/71 example from FPVShutter, see docs/action2.md. */
    uint8_t data[] = {0, 1, 0x21, 0x59, 0, 0, 0xa8, 0x2b, 0, 0, 0, 0, 0, 0, 0xe4, 2, 0, 0};
    duml_frame_t f = {.command_id = A2_SPACE, .payload = data, .payload_length = sizeof(data)};
    info.space_query.pending = true;
    assert(action2_read_reply(&info, &f, 0));
    action2_snapshot(&info, 0, true, &v);
    assert(v.remain_time_valid && v.remain_time == 740 && v.remain_capacity == 11176 && v.total_capacity == 22817);
    action2_snapshot(&info, 0, false, &v);
    assert(!v.remain_time_valid && !v.remain_capacity_valid && !v.total_capacity_valid);
    data[7] = 0xff; /* free > total */
    info.space_query.pending = true;
    assert(!action2_read_reply(&info, &f, 1));
    data[6] = data[7] = 0;
    memset(data + 14, 0xff, 4);
    info.space_query.pending = true;
    assert(action2_read_reply(&info, &f, 2));
    action2_snapshot(&info, 2, true, &v);
    assert(v.storage_valid && v.storage == 1 && !v.remain_time_valid && v.remain_capacity_valid && !v.remain_capacity);
}

int main(void)
{
    storage_limits();
    dji_action2_init(NULL);
    delay_identity = true;
    TickType_t before_probe = tick;
    assert(dji_action2_begin_session() == ESP_OK && state().stage == DJI_ACTION2_WAITING_APPROVAL);
    assert(tick - before_probe == 200 + 20 + 120 && !identity_pending);
    delay_identity = false;
    const uint8_t paired[] = {0,1}, ok = 0;
    fail_commit = true;
    reply(7, 0x53, pair_seq, 0x0745, paired, sizeof(paired));
    assert(state().profile_save_error);
    fail_commit = false;
    remember_profile();
    assert(!state().profile_save_error);
    assert(dji_action2_is_ready() && worker && !state().recording_valid);
    assert(dji_action2_set_recording(true, false) != ESP_OK);
    const uint8_t photo[10] = {[9]=A2_PHOTO};
    assert(poll_info(A2_MODE, false));
    reply(1, 0x53, (uint16_t)(mode_seq - 1), 0x02eb, photo, sizeof(photo));
    reply(5, 0x53, mode_seq, 0x02eb, photo, sizeof(photo));
    reply(1, 2, mode_seq, 0x02eb, photo, sizeof(photo));
    assert(!state().snapshot.mode_valid);
    tick += 1500;
    reply(1, 0x53, mode_seq, 0x02eb, photo, sizeof(photo));
    assert(!state().snapshot.mode_valid);
    camera_mode = A2_VIDEO; status = 1;
    run_worker(4);
    dji_action2_state_t c = state();
    camera_snapshot_t v = c.snapshot;
    assert(c.recording_valid && !c.recording && !c.saving && v.mode_valid && v.video_mode);
    assert(v.parameters_valid && !strcmp(v.parameters, "4K60 4:3"));
    assert(v.total_capacity_valid && v.total_capacity == 64000 && v.remain_capacity_valid && v.remain_capacity == 12000);
    assert(v.remain_time_valid && v.remain_time == 1234 && v.storage_valid && !v.storage);
    assert(c.battery_valid && v.battery == 87 && v.battery_mv_valid && v.battery_mv == 4123);
    assert(v.battery_temp_valid && v.battery_temp_c10 == -5 && v.battery_ma_valid && v.battery_ma == -615);
    tick += 4000; push_status(1);
    assert(!state().snapshot.mode_valid && !state().snapshot.parameters_valid && state().snapshot.total_capacity_valid);
    tick += 2000;
    assert(!state().snapshot.total_capacity_valid && state().battery_valid);
    tick += 3500;
    assert(!state().recording_valid && !state().battery_valid && !state().snapshot.battery_mv_valid);
    push_status(0x41);
    assert(state().snapshot.starting && !state().recording_valid && dji_action2_set_recording(true, true) != ESP_OK);
    tick += 5000;
    assert(!state().snapshot.starting);
    push_status(1);
    /* A rejected query in the same millisecond must not reuse a prior video reply. */
    assert(poll_info(A2_MODE, false) && state().snapshot.video_mode);
    space_result = SPACE_FAILED;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts);
    space_result = SPACE_INVALID;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts);
    space_result = SPACE_FULL;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts && state().snapshot.storage == 1);
    space_result = SPACE_OK;
    assert(poll_info(A2_SPACE, false));
    camera_mode = 0xff;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts);
    camera_mode = 0; /* Known mode must not silently fall back when the read times out. */
    assert(dji_action2_set_recording(true, false) != ESP_OK && !starts);
    camera_mode = A2_PHOTO;
    assert(dji_action2_set_recording(true, false) != ESP_OK && !switches && !starts);
    assert(state().snapshot.photo_mode && !state().snapshot.parameters_valid);
    reject_write = true;
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 1 && !starts);
    reject_write = false; switched_mode = A2_PHOTO; after_switch = 1;
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 2 && !starts);
    switched_mode = 0; /* Fresh idle status, but no mode readback. */
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 3 && !starts);
    camera_mode = A2_PHOTO; switched_mode = A2_VIDEO; after_switch = 0; /* Video, but no fresh idle. */
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 4 && !starts);
    camera_mode = A2_PHOTO; after_switch = 1;
    space_result = SPACE_SILENT;
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 5 && !starts);
    camera_mode = A2_PHOTO;
    space_result = SPACE_FULL;
    assert(dji_action2_set_recording(true, true) != ESP_OK && switches == 6 && !starts);
    assert(state().snapshot.video_mode && state().snapshot.storage == 1);
    space_result = SPACE_OK;
    assert(poll_info(A2_SPACE, false) && dji_action2_set_recording(true, true) == ESP_OK && starts == 1);
    assert(state().command_pending && !state().recording_valid);
    reply(1, 0x53, (uint16_t)(record_seq - 1), 0x0202, &ok, 1);
    reply(5, 0x53, record_seq, 0x0202, &ok, 1);
    assert(state().command_pending);
    reply(1, 0x53, record_seq, 0x0202, &ok, 1);
    assert(!state().command_pending && !state().recording_valid);
    push_status(0x41);
    assert(state().snapshot.starting && !state().recording_valid && !state().recording);
    push_status(0x81);
    assert(state().recording && state().recording_valid && !state().snapshot.starting);
    camera_mode = A2_PHOTO;
    assert(poll_info(A2_MODE, false));
    unsigned prior_reads = space_reads;
    space_result = SPACE_FAILED;
    assert(dji_action2_set_recording(false, true) == ESP_OK && stops == 1 && switches == 6);
    assert(space_reads == prior_reads);
    space_result = SPACE_OK;
    assert(dji_action2_set_recording(false, true) != ESP_OK && stops == 1);
    status = 0;
    run_worker(7);
    assert(!state().command_pending && state().last_command_result == -3 && stops == 1);
    push_status(0xc1);
    assert(state().saving && dji_action2_set_recording(true, true) != ESP_OK);
    disconnect_cb();
    assert(!state().recording_valid && !state().snapshot.mode_valid && !state().battery_valid);
    /* Only silence after a successfully submitted query permits the legacy
     * 02/70 fallback, and only with automatic mode switching disabled. */
    dji_action2_reset();
    assert(dji_action2_begin_session() == ESP_OK);
    reply(7, 0x53, pair_seq, 0x0745, paired, sizeof(paired));
    push_status(1);
    mode_error = MODE_WRITE_FAILED;
    assert(dji_action2_set_recording(true, false) != ESP_OK && starts == 1 && !state().command_pending);
    mode_error = MODE_REJECTED;
    assert(dji_action2_set_recording(true, false) != ESP_OK && starts == 1 && !state().command_pending);
    mode_error = MODE_OK;
    camera_mode = 0xff;
    assert(dji_action2_set_recording(true, false) != ESP_OK);
    camera_mode = 0;
    assert(dji_action2_set_recording(true, true) != ESP_OK && starts == 1);
    space_result = SPACE_SILENT;
    assert(dji_action2_set_recording(true, false) == ESP_OK && starts == 2 && switches == 6);
    space_result = SPACE_OK;
    /* A silent DUML session gets one recovery attempt, then a BLE reconnect.
     * Neither operation retries the unacknowledged start. */
    unsigned previous = sessions;
    cycles = 42;
    if (!setjmp(pause_worker)) worker(NULL);
    assert(cycles == 2 && sessions == previous + 1 && !dji_action2_is_ready());
    assert(starts == 2 && stops == 1 && !state().command_pending);
    simulate_boot = true;
    memset(persisted, 0, 7);
    dji_action2_load_profile();
    assert(s_mac[0] == 99 && !s_address_type);
    unsigned baseline = profile_writes;
    for (int i = 0; i < 3; ++i) {
        dji_action2_reset();
        assert(dji_action2_begin_selected() == ESP_OK);
        push_status(1);
        reply(7, 0x53, pair_seq, 0x0745, paired, sizeof(paired));
        assert(!dji_action2_confirm_selected() && profile_writes == baseline);
        if (i) {
            fail_commit = i == 1;
            push_status(1);
            assert(dji_action2_confirm_selected());
            ++baseline;
            assert(profile_writes == baseline && state().profile_save_error == fail_commit);
        }
        disconnect_cb();
        dji_action2_load_profile();
        assert(s_mac[0] == (i == 2 ? 1 : 99) && s_address_type == (i == 2));
    }
    puts("Action 2 session, DUML telemetry, expiry, mode readback, REC confirmation and STOP guards passed.");
    return 0;
}
