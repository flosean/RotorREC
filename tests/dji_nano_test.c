#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#define RR_CONTROLLER_HOST_TEST
#define RR_NANO_HOST_TEST
#include "camera_controller_test_platform.h"
#include "camera/dji/dji_duml.h"
#include "../components/dji_camera_sdk/ble/camera_picker.c"

#define ESP_ERR_NVS_NOT_FOUND 0x1102
static uint32_t tick, writes, starts, stops, connects, saves;
static uint8_t id[16], peer[7], last[80];
static size_t last_len;
static bool selected, has_id, known, fail_target;
static void (*notification)(const uint8_t *, size_t);
static jmp_buf done;
static unsigned scenario;
controller_ble_profile_t s_ble_profile = {.conn_id = 4, .notify_char_handle = 10,
    .write_char_handle = 20, .remote_bda = {1,2,3,4,5,6}};
static void esp_fill_random(void *p, size_t n) { memset(p, 0xab, n); }
uint32_t esp_random(void) { return 1234; }
int64_t esp_timer_get_time(void) { return (int64_t)tick * 1000; }
static void ble_select_nano(bool enabled) { selected = enabled; }
static void ble_set_notify_callback(void (*cb)(const uint8_t *, size_t)) { notification = cb; }
void ble_get_diagnostics(ble_diagnostics_t *d) { *d = (ble_diagnostics_t){.address_type=1, .mtu=500}; }
int connect_logic_ble_init(void) { assert(selected); return 0; }
connect_state_t connect_logic_get_state(void) {
    return s_ble_profile.connection_status.is_connected ? BLE_CONNECTED : BLE_INIT_COMPLETE;
}
void ble_set_reconnect_target(const uint8_t *addr, uint8_t type) {
    if (picker_pairing()) assert(picker_matches(addr, type));
    else assert(known && !memcmp(addr, peer, 6) && type == 1);
}
int connect_logic_ble_connect(bool remembered) {
    assert(remembered == (known || picker_pairing()));
    ++connects;
    s_ble_profile.connection_status.is_connected = true;
    return 0;
}
int connect_logic_ble_disconnect(void) { s_ble_profile.connection_status.is_connected = false; return 0; }
bool management_active(void) { return false; }
BaseType_t xTaskCreate(void (*task)(void *), const char *name, unsigned stack, void *arg,
                       unsigned priority, TaskHandle_t *handle)
{
    (void)name; (void)stack; (void)priority; (void)handle;
    task(arg);
    return pdPASS;
}
int nvs_open(const char *name, int mode, nvs_handle_t *h) {
    assert(!strcmp(name, "dji_nano") && mode == NVS_READWRITE);
    *h = 3; return ESP_OK;
}
int nvs_set_blob(nvs_handle_t h, const char *key, const void *v, size_t n) {
    assert(h == 3);
    if (!strcmp(key, "id")) { assert(!has_id && n == sizeof(id)); memcpy(id,v,n); has_id = true; }
    else {
        assert(!strcmp(key, "target") && n == sizeof(peer));
        if (fail_target) return ESP_FAIL;
        memcpy(peer,v,n); known = true; ++saves;
    }
    return ESP_OK;
}
int nvs_get_blob(nvs_handle_t h, const char *key, void *v, size_t *n) {
    assert(h == 3);
    if (!strcmp(key, "id")) {
        if (!has_id) return ESP_ERR_NVS_NOT_FOUND;
        assert(*n == sizeof(id)); memcpy(v,id,*n);
    } else {
        if (!known) return ESP_ERR_NVS_NOT_FOUND;
        assert(!strcmp(key,"target") && *n == sizeof(peer)); memcpy(v,peer,*n);
    }
    return ESP_OK;
}
void nvs_close(nvs_handle_t h) { assert(h == 3); }
int nvs_commit(nvs_handle_t h) { assert(h == 3); return ESP_OK; }
static int ble_write_with_response(uint16_t conn, uint16_t handle, const uint8_t *p, size_t n) {
    assert(conn==4 && handle==10 && n==2 && p[0]==1 && p[1]==0);
    return ESP_OK;
}
static int ble_write_without_response(uint16_t conn, uint16_t handle, const uint8_t *p, size_t n) {
    duml_frame_t f = {0};
    assert(conn==4 && handle==20 && p[4]==2 && duml_parse(p,n,&f));
    assert(f.command_set != 0x53); /* No automatic wake. */
    if (f.command_set==2 && f.command_id==2) {
        assert(f.payload_length==1 && f.flags==0x40 && p[5]==1);
        if (*f.payload) ++starts; else ++stops;
    }
    assert(n <= sizeof(last)); memcpy(last,p,n); last_len=n; ++writes;
    return ESP_OK;
}

#include "../main/camera/dji/dji_nano.c"

static void frame(uint8_t src, uint16_t seq, uint8_t flags, uint16_t cmd, const uint8_t *p, size_t n)
{
    uint8_t bytes[112];
    size_t len = duml_build(bytes, sizeof(bytes), src, 2, seq, flags, (uint8_t)(cmd>>8), (uint8_t)cmd, p, n);
    assert(len && notification);
    notification(bytes,7); notification(bytes+7,len-7);
}
static uint8_t status[60] = {[0]=1, [4]=1, [6]=200, [10]=16, [17]=30, [29]=9, [57]=1};
static void push(uint8_t flags) { status[0]=flags; frame(1,7,0,0x0280,status,sizeof(status)); }
static camera_controller_state_t read_state(void) {
    camera_controller_state_t c; dji_nano_get_state(&c); return c;
}
static void timer_windows(void)
{
    /* Send actual fragmented DUML frames. High bytes deliberately disagree
     * with a 32-bit interpretation. These are synthetic, not camera traces. */
    const uint16_t values[] = {0, 1, 254, 255, 256, 257, 3600, 65534, UINT16_MAX};
    const unsigned count = sizeof(values)/sizeof(values[0]);
    unsigned prior = writes;
    for (unsigned i=0; i<count; ++i) {
        uint16_t rec = values[i], left = values[count-i-1];
        uint8_t raw[8] = {(uint8_t)left,(uint8_t)(left>>8),0xa5,0x17,
                          (uint8_t)rec,(uint8_t)(rec>>8),0x5a,0x29};
        memcpy(status+17,raw,4);
        memcpy(status+29,raw+4,4);
        push(0x81);
        camera_controller_state_t c = read_state();
        assert(c.recording_valid && c.recording && !memcmp(c.snapshot.nano_time_bytes,raw,8));
        assert(c.snapshot.record_time==rec && c.snapshot.remain_time==left);
        assert(c.snapshot.record_time_valid==(rec!=UINT16_MAX));
        assert(c.snapshot.remain_time_valid==(left!=UINT16_MAX));
    }
    memset(status+17,255,4); memset(status+29,255,4);
    push(0x81);
    assert(!read_state().snapshot.remain_time_valid && !read_state().snapshot.record_time_valid);
    memset(status+17,0,4); memset(status+29,0,4);
    status[17]=30; status[29]=9;
    push(0xc1); assert(read_state().saving && !read_state().snapshot.record_time_valid);
    push(1); assert(!read_state().snapshot.record_time_valid);
    push(0x81); tick += STATUS_MS;
    assert(!read_state().snapshot.valid && !read_state().snapshot.record_time_valid);
    assert(!read_state().snapshot.nano_time_bytes[4] && writes == prior);
    push(1);
}
static void paired(bool approval) {
    uint8_t reply[2]={0,approval ? 2 : 1};
    frame(7,s.pair_seq,0xc0,0x0745,reply,2);
}

/* The real worker runs through an initial pairing, then reuses the saved address.
 * Time advances without hardware and the radio drops during a recording. */
void vTaskDelay(TickType_t ms)
{
    tick += ms;
    if (!scenario) return;
    assert(tick < 90000);
    if (ms == 1000 && scenario>=2) longjmp(done,1);
    if (!notification || ms != 120) return;
    if (s.state.phase == CAMERA_PHASE_VERIFYING) {
        if (scenario == 2) {
            const uint8_t denied[2] = {0,0};
            frame(7,s.pair_seq,0xc0,0x0745,denied,2);
        } else paired(false);
    } else if (s.state.phase == CAMERA_PHASE_WAITING_STATUS) {
        assert(!read_state().snapshot.record_time_valid);
        status[30] = connects == 2 ? 1 : 0;
        push(0x81);
        assert(read_state().snapshot.record_time == (connects == 2 ? 265u : 9u));
        status[30] = 0;
        assert(read_state().command_pending && dji_nano_request_recording(false)==ESP_ERR_INVALID_STATE);
    } else if (s.state.phase == CAMERA_PHASE_READY && known) {
        assert(read_state().recording && !starts && !stops);
        if (connects==1) connect_logic_ble_disconnect();
        else longjmp(done,1);
    }
}

static void select_nano(void)
{
    const uint8_t stronger[6] = {99}, empty[] = {0};
    char report[300];
    assert(picker_begin(tick) && picker_report(report, sizeof(report), tick) > 0);
    observe(stronger, 1, -30, empty, 1, 0);
    observe(s_ble_profile.remote_bda, 1, -60, empty, 1, 0);
    scan_end(true);
    assert(picker_choose(pick.id, 1, tick));
    dji_nano_request_pairing();
}

int main(void)
{
    assert(dji_nano_init()==ESP_OK && has_id && !s_saved);
    scenario=3; fail_target=true;
    select_nano();
    if (!setjmp(done)) dji_nano_start();
    assert(pick.phase == PICK_SAVE_ERROR);
    assert(!connected() && read_state().profile_save_error && !known && !s_saved);
    fail_target=false; connects=0;
    scenario=1;
    select_nano();
    if (!setjmp(done)) dji_nano_start();
    assert(pick.phase == PICK_SAVED);
    assert(connects==2 && saves==1 && peer[6]==1 && !memcmp(peer,s_ble_profile.remote_bda,6));
    assert(dji_nano_init()==ESP_OK && s_saved);
    scenario=2;
    s_ble_profile.remote_bda[0] = 2;
    select_nano();
    if (!setjmp(done)) dji_nano_start();
    assert(pick.phase == PICK_FAILED && peer[0] == 1);
    s_ble_profile.remote_bda[0] = 1;
    assert(!connected() && read_state().phase==CAMERA_PHASE_PAIR_REJECTED && saves==1);
    scenario=0;
    connect_logic_ble_connect(true);
    reset_session(CAMERA_PHASE_SCANNING);
    assert(open_session() && last_len==51 && last[5]==7 && last[9]==7 && last[10]==0x45);
    assert(last[11]==32 && last[12]=='a' && last[43]=='b' && last[44]==4 && !memcmp(last+45,"2234",4));
    assert(read_state().phase==CAMERA_PHASE_VERIFYING && read_state().pairing_code==2234);
    push(0x81);
    const uint8_t yes=1, ok=0;
    frame(7,127,0x40,0x0746,&yes,1);
    assert(!s.approved && !s.reply_approval && dji_nano_request_recording(true)==ESP_ERR_INVALID_STATE);
    paired(true);
    frame(7,127,0x40,0x0746,&yes,1);
    uint32_t ping=tick;
    unsigned setup=0;
    assert(service(tick,&ping,&setup) && last[5]==7 && last[7]==127 && last[8]==0xc0 && last[10]==0x46);
    assert(read_state().phase==CAMERA_PHASE_WAITING_STATUS);
    frame(0x48,123,0x40,0x0081,NULL,0);
    frame(0x28,124,0x40,0x0074,&yes,1);
    assert(service(tick,&ping,&setup) && last[5]==0x48 && last[7]==123 && last_len==77);
    assert(service(tick,&ping,&setup) && last[5]==0x28 && last[7]==124 && last[10]==0x74 && last[11]==1);
    tick+=1000;
    assert(service(tick,&ping,&setup) && last[5]==0xf0 && last[10]==0x2b && last[11]==1 && last[12]==1);
    assert(service(tick,&ping,&setup) && last[5]==0x88 && last[10]==0x32);
    assert(service(tick,&ping,&setup) && last[5]==0x28 && last[10]==0x99 && last[24]==18);
    frame(1,1,0,0x0280,status,36);
    frame(1,1,0xc0,0x0280,status,60);
    frame(5,1,0,0x0280,status,60);
    assert(!read_state().recording_valid);
    push(1);
    uint8_t battery[34] = {[20]=68,[27]=0x40};
    frame(5,8,0,0x0d02,battery,sizeof(battery));
    uint8_t fmt[43] = {2,6, [13]=18,[39]=2,[41]=103,[42]=2};
    memcpy(fmt+15,"cam_video_param_v2",18);
    frame(0x28,8,0,0x0099,fmt,sizeof(fmt));
    camera_controller_state_t c=read_state();
    assert(c.recording_valid && !c.recording && c.battery_valid && c.snapshot.battery==68);
    assert(c.snapshot.remain_capacity==4096 && c.snapshot.remain_time==30);
    assert(c.snapshot.parameters_valid && !strcmp(c.snapshot.parameters,"4K 4:3 25FPS"));
    frame(1,1,0,0x0280,status,36);
    assert(!read_state().recording_valid && dji_nano_request_recording(true)!=ESP_OK);
    push(0); assert(!read_state().recording_valid);
    push(1);
    assert(dji_nano_request_recording(true)==ESP_OK && dji_nano_request_recording(true)!=ESP_OK);
    assert(service(tick,&ping,&setup) && starts==1);
    frame(1,s.record_seq,0xc0,0x0202,&ok,1);
    assert(read_state().command_pending && !read_state().recording);
    push(1); assert(read_state().command_pending);
    push(0x81); c=read_state();
    assert(!c.command_pending && c.recording && c.snapshot.record_time_valid && c.snapshot.record_time==9);
    assert(dji_nano_request_recording(false)==ESP_OK && service(tick,&ping,&setup) && stops==1);
    frame(1,s.record_seq,0xc0,0x0202,&ok,1);
    push(0xc1);
    assert(read_state().saving && read_state().command_pending && dji_nano_request_recording(true)!=ESP_OK);
    push(1); assert(!read_state().command_pending && !read_state().recording);
    status[3]=0x40; push(1);
    assert(!read_state().recording_valid && !strcmp(read_state().snapshot.mode,"PLAYBACK"));
    status[3]=0; status[57]=0; push(1);
    assert(!read_state().recording_valid && !read_state().snapshot.parameters_valid);
    status[4]=0; status[57]=5; push(1);
    assert(!read_state().recording_valid && dji_nano_request_recording(true)!=ESP_OK);
    status[4]=1; status[57]=1; status[10]=0; push(1);
    assert(read_state().snapshot.storage==1 && dji_nano_request_recording(true)!=ESP_OK);
    status[6]=0; push(1);
    assert(!read_state().snapshot.storage_valid && dji_nano_request_recording(true)!=ESP_OK);
    status[6]=200; status[10]=16; push(1);
    assert(dji_nano_request_recording(true)==ESP_OK);
    status[10]=0; push(1);
    assert(service(tick,&ping,&setup) && starts==1 && !read_state().command_pending);
    push(0x81);
    assert(dji_nano_request_recording(false)==ESP_OK && service(tick,&ping,&setup));
    tick+=COMMAND_MS;
    assert(service(tick,&ping,&setup) && !read_state().command_pending && stops==2);
    assert(!read_state().recording_valid && read_state().last_command_result==-3);
    push(1); tick+=3000; push(1);
    assert(!read_state().battery_valid && read_state().snapshot.parameters_valid);
    status[10]=16; push(1);
    /* A change after enqueue must inhibit the write just as it would a new request. */
    assert(dji_nano_request_recording(true)==ESP_OK);
    status[3]=0x40; push(1);
    assert(service(tick,&ping,&setup) && starts==1 && !read_state().command_pending);
    status[3]=0; push(1);
    assert(dji_nano_request_recording(true)==ESP_OK && service(tick,&ping,&setup));
    const uint8_t error=0xdf;
    frame(1,(uint16_t)(s.record_seq-1),0xc0,0x0202,&error,1);
    assert(read_state().command_pending);
    frame(1,s.record_seq,0xc0,0x0202,&error,1);
    assert(!read_state().command_pending && read_state().last_command_result==-0xdf);
    timer_windows();
    /* Synthetic cycles exercise stale ACKs and timer wrap. File integrity needs a camera. */
    tick=UINT32_MAX-1500; ping=tick;
    for (unsigned i=0; i<20; ++i) {
        push(1);
        assert(dji_nano_request_recording(true)==ESP_OK && service(tick,&ping,&setup));
        frame(1,s.record_seq,0xc0,0x0202,&ok,1);
        tick+=860; push(0x81);
        assert(read_state().recording && !read_state().command_pending);
        tick+=1000;
        assert(dji_nano_request_recording(false)==ESP_OK && service(tick,&ping,&setup));
        frame(1,s.record_seq,0xc0,0x0202,&ok,1);
        tick+=2400; push(1);
        assert(!read_state().recording && !read_state().command_pending);
        assert(starts==3+i && stops==3+i);
    }
    connect_logic_ble_disconnect();
    assert(!read_state().recording_valid && !read_state().snapshot.valid);
    puts("Nano session, pairing, reconnect during REC, DUML status, command guards and telemetry passed.");
    return 0;
}
