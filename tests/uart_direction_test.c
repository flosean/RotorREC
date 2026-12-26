/* Exercise the actual bridge task with virtual GPIO pulls, UART bytes and time. */
#define RR_HOST_TEST
#define RR_CONTROLLER_HOST_TEST
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "management/management.h"
#include "betaflight/msp_v2.h"

static int pin_a, pin_b;
#define CONFIG_BF_CAM_UART_TX_GPIO pin_a
#define CONFIG_BF_CAM_UART_RX_GPIO pin_b
#define CONFIG_BF_CAM_UART_BAUD 115200
#define CONFIG_IDF_TARGET_ESP32C3 1
#define CONFIG_BF_CAM_LED_GPIO 10
#define GPIO_IS_VALID_OUTPUT_GPIO(n) ((n) >= 0 && (n) < 32)
#define UART_PIN_NO_CHANGE (-1)
#define GPIO_PULLDOWN_ONLY 1
#define GPIO_PULLUP_ONLY 2
#define GPIO_MODE_INPUT 1
#define GPIO_PULLUP_ENABLE 1
#define GPIO_PULLDOWN_DISABLE 0
#define GPIO_INTR_DISABLE 0
#define UART_DATA_8_BITS 8
#define UART_PARITY_DISABLE 0
#define UART_STOP_BITS_1 1
#define UART_HW_FLOWCTRL_DISABLE 0
#define UART_SCLK_DEFAULT 0
#define pdPASS 1
#define ESP_ERR_NO_MEM 0x101
#define ESP_LOGI(tag,...) do { (void)(tag); if (0) printf(__VA_ARGS__); } while (0)
#define ESP_LOGW ESP_LOGI
#define esp_err_to_name(e) ((void)(e), "simulated")
typedef struct { uint64_t pin_bit_mask; int mode, pull_up_en, pull_down_en, intr_type; } gpio_config_t;
typedef struct { int baud_rate, data_bits, parity, stop_bits, flow_ctrl, source_clk; } uart_config_t;
static struct {
    int64_t us, limit, powered_at, hello_at, exit_at;
    int peer_tx, tx, rx, pull[32], minor, switches, listens, sensed;
    unsigned api, variants, statuses, osd, ticks, starts, stops, confirms;
    bool ambiguous, stuck_low, noisy, active, reset, recording, lose, failsafe, high_start;
    bool inject, bad_crc, other, stop_writes, fail_pull, fail_route;
    bool saved_stop, review_osd;
    bool refuse_start, saw_refused, saw_low_gate, saw_queued, saw_retry;
    unsigned arm_at, ready_at;
    uint8_t saved_seconds;
    camera_protocol_t protocol;
    uint8_t bytes[128], hello[20];
    size_t pending;
    rr_parser_t parser;
    rr_settings_t settings;
} f;
static jmp_buf finish;
int64_t esp_timer_get_time(void) { return f.us; }
static void advance(int us) {
    f.us += us;
    if (f.limit && f.us >= f.limit) longjmp(finish, 1);
}
static void esp_rom_delay_us(int us) { advance(us); }
static void vTaskDelay(int ms) { advance(ms * 1000); }
static int gpio_config(const gpio_config_t *g) {
    assert(!f.active && !f.confirms);
    assert(g->mode == GPIO_MODE_INPUT && g->pin_bit_mask == ((1ULL << pin_a) | (1ULL << pin_b)));
    f.tx = -1; f.pull[pin_a] = f.pull[pin_b] = GPIO_PULLUP_ONLY;
    return ESP_OK;
}
static int gpio_set_pull_mode(int pin, int mode) {
    assert(f.tx < 0 && (pin == pin_a || pin == pin_b));
    if (f.fail_pull) return ESP_FAIL;
    f.pull[pin] = mode;
    return ESP_OK;
}
static int gpio_get_level(int pin) {
    if (f.stuck_low && pin == pin_a) return 0;
    if (f.pull[pin] == GPIO_PULLUP_ONLY) return 1;
    if (f.noisy && pin == f.peer_tx && ++f.sensed == 2) return 0;
    return f.us >= f.powered_at && (f.ambiguous || pin == f.peer_tx);
}
static int uart_set_pin(int uart, int tx, int rx, int rts, int cts) {
    assert(uart == 1 && rts == -1 && cts == -1 && !f.active && !f.confirms);
    if (f.fail_route) return ESP_FAIL;
    f.rx = rx;
    if (tx < 0) { assert(f.tx < 0); ++f.listens; }
    else {
        assert(rx == f.peer_tx && tx != f.peer_tx && f.us >= f.powered_at);
        assert((tx == pin_a && rx == pin_b) || (tx == pin_b && rx == pin_a));
        ++f.switches; f.tx = tx;
    }
    return ESP_OK;
}
int uart_wait_tx_done(int uart, int ticks) { assert(uart == 1 && ticks > 0); return ESP_OK; }
static int uart_flush_input(int uart) { assert(uart == 1); f.pending = 0; return ESP_OK; }
static int uart_read_bytes(int uart, uint8_t *out, size_t size, int ticks) {
    assert(uart == 1);
    advance(ticks * 1000);
    if (!f.pending && f.inject && f.us >= f.hello_at) {
        if (f.hello_at) f.hello_at += 5000000;
        if (f.rx == f.peer_tx) {
            f.inject = false;
            memcpy(f.bytes, f.hello, 20); f.pending = 20;
        }
    }
    size_t n = f.pending > 7 ? 7 : f.pending;
    assert(n <= size);
    memcpy(out, f.bytes, n); f.pending -= n;
    memmove(f.bytes, f.bytes + n, f.pending);
    return (int)n;
}
int uart_write_bytes(int uart, const void *data, size_t n) {
    const uint8_t *wire = data;
    assert(uart == 1 && f.tx >= 0 && f.tx != f.peer_tx && !f.active && !f.stop_writes);
    assert(n >= 9 && !memcmp(wire, "$X<", 3));
    uint16_t cmd = wire[4] | (uint16_t)(wire[5] << 8);
    uint8_t p[21] = {0};
    size_t len = 0;
    switch (cmd) {
    case MSP_API_VERSION: ++f.api; p[1] = 1; p[2] = (uint8_t)f.minor; len = 3; break;
    case MSP_FC_VARIANT: ++f.variants; memcpy(p, f.other ? "INAV" : "BTFL", 4); len = 4; break;
    case MSP_BOXIDS: assert(f.confirms); p[1] = 27; p[2] = 40; len = 3; break;
    case MSP_STATUS:
        assert(f.confirms); ++f.statuses;
        if (f.lose && f.statuses >= 6 && f.statuses <= 8) return (int)n;
        p[16] = 5; p[17] = f.failsafe ? 4 : 0;
        if (f.high_start || (f.statuses >= 6 && f.statuses <= 12)) p[6] = 4;
        if (f.arm_at && f.statuses >= f.arm_at) p[6] |= 1;
        len = sizeof(p); break;
    case MSP_V2_SET_TEXT:
        assert(f.confirms && f.statuses); ++f.osd;
        if (n >= 11 + strlen("!REC STILL ON") &&
            !memcmp(wire + 10, "!REC STILL ON", strlen("!REC STILL ON"))) f.review_osd = true;
        break;
    default: assert(0);
    }
    assert(!f.pending);
    f.pending = msp_v2_build_request(cmd, p, len, f.bytes, sizeof(f.bytes));
    f.bytes[2] = '>';
    if (f.bad_crc) f.bytes[f.pending - 1] ^= 1;
    return (int)n;
}
static int uart_param_config(int uart, const uart_config_t *c) { assert(uart == 1 && c->baud_rate == 115200); return ESP_OK; }
static int uart_driver_install(int u, int r, int t, int q, void *event, int flags) {
    assert(u == 1 && r && t && !q && !event && !flags); return ESP_OK;
}
static void uart_driver_delete(int uart) { assert(uart == 1); }
static int xTaskCreate(void (*task)(void *), const char *name, int stack, void *arg, int priority, void *out) {
    assert(task && name && stack >= 8192 && !arg && priority && !out); return pdPASS;
}
void management_observe_uart(int tx, int rx, bool swapped, bool msp) {
    assert(f.tx == tx && f.rx == rx && swapped == (rx == pin_a));
    if (msp) { assert(f.variants && !f.other && f.minor >= 47); ++f.confirms; }
}
void management_tick(void) {
    ++f.ticks;
    if (f.active && f.exit_at && f.us >= f.exit_at) {
        f.active = false;
        f.stop_writes = false;
    }
}
bool management_active(void) { return f.active; }
static uint32_t direction;
uint32_t management_uart_direction(void) { return direction; }
bool management_take_control_reset(void) { bool reset = f.reset; f.reset = false; return reset; }
void management_feed(uint8_t byte) {
    rr_packet_t packet;
    if (rr_feed(&f.parser, byte, &packet)) {
        assert(packet.command == RR_HELLO && f.tx >= 0 && packet.session == 42);
        f.active = f.reset = true;
    }
}
const rr_settings_t *management_settings(void) { return &f.settings; }
const rr_osd_layout_t *management_osd_layout(void) { return NULL; }
esp_err_t management_stop_load(bool *pending, uint8_t *remaining) {
    *pending = f.saved_stop; *remaining = f.saved_seconds; return ESP_OK;
}
void management_fc_state(bool valid, bool armed, bool failsafe) { (void)valid; (void)armed; (void)failsafe; }
void management_observe_osd(bool ack, bool rejected) { assert(ack && !rejected); }
void management_observe_control(rr_control_sample_t s, const camera_controller_state_t *c) {
    if (s.refused) {
        assert(f.refuse_start && s.request == 1 && !c->recording);
        f.saw_refused = true;
    }
    if (s.start_retry) {
        assert(s.request == 1 && f.starts >= 2);
        f.saw_retry = true;
    }
    f.saw_low_gate |= s.waiting_low && s.user == 1;
    f.saw_queued |= s.pending_start && c->phase == CAMERA_PHASE_RECONNECTING && s.request == -1;
}
void camera_controller_get_state(camera_controller_state_t *s) {
    *s = (camera_controller_state_t){.protocol = f.protocol, .phase = CAMERA_PHASE_READY,
        .recording_valid = true, .recording = f.recording};
    if (f.statuses < f.ready_at) {
        s->phase = CAMERA_PHASE_RECONNECTING;
        s->recording_valid = s->recording = false;
    }
}
void camera_controller_stop_status(uint8_t n, bool review, uint32_t seq) {
    (void)seq; assert(!review || !n);
}
esp_err_t camera_controller_persist_stop(bool pending, uint8_t delay, uint32_t seq) {
    (void)seq; f.saved_stop = pending; f.saved_seconds = delay; return ESP_OK;
}
esp_err_t camera_controller_automate_recording(bool start, uint32_t seq) {
    (void)seq; assert(f.confirms && !f.active && !f.failsafe);
    if (start) ++f.starts; else ++f.stops;
    if (start && f.refuse_start) return ESP_FAIL;
    f.recording = start; return ESP_OK;
}
esp_err_t camera_controller_request_hilight(void) { assert(0); return ESP_FAIL; }
#include "../main/betaflight/bf_bridge.c"

static void reset(int peer_tx) {
    memset(&f, 0, sizeof(f));
    f.tx = f.rx = -1; f.peer_tx = peer_tx; f.minor = 49;
    f.settings = rr_settings_defaults(40);
    rr_packet_t hello = {.command = RR_HELLO, .session = 42};
    assert(rr_encode(&hello, f.hello) == 20);
}
static void run_for(int ms) {
    f.limit = f.us + (int64_t)ms * 1000;
    if (!setjmp(finish)) bridge_task(NULL);
    assert(f.ticks);
}
static void restart_with_unconfirmed_stop(void) {
    const camera_protocol_t cameras[] = {CAMERA_PROTOCOL_GOPRO, CAMERA_PROTOCOL_DJI_RSDK,
        CAMERA_PROTOCOL_DJI_ACTION2, CAMERA_PROTOCOL_DJI_NANO};
    for (unsigned i = 0; i < sizeof(cameras)/sizeof(cameras[0]); ++i) {
        for (unsigned mode = RR_RECORD_USER; mode <= RR_RECORD_COMBI; ++mode) {
            reset(pin_b);
            f.settings.record_mode = (rr_record_mode_t)mode;
            f.protocol = cameras[i];
            f.saved_stop = f.recording = f.high_start = true;
            f.saved_seconds = mode == RR_RECORD_ARM ? 5 : 0;
            run_for(7000);
            assert(f.confirms && f.recording && !f.stops && !f.starts);
            assert(f.review_osd && f.saved_stop);
        }
        /* Run through real MSP frames, including boot with the camera
         * unavailable, a second power cut, re-arm and a later new flight. */
        reset(pin_b);
        f.settings.record_mode = RR_RECORD_ARM;
        f.protocol = cameras[i];
        f.saved_stop = f.recording = true;
        f.saved_seconds = 2;
        f.ready_at = 35;
        run_for(5000);
        assert(f.review_osd && f.saved_stop && !f.stops && !f.starts);
        uint8_t remaining = f.saved_seconds;
        reset(pin_b);
        f.settings.record_mode = RR_RECORD_ARM;
        f.protocol = cameras[i];
        f.saved_stop = f.recording = true;
        f.saved_seconds = remaining;
        f.arm_at = 8;
        run_for(6000);
        assert(f.review_osd && !f.saved_stop && !f.stops && !f.starts && f.recording);
        reset(pin_b);
        f.settings.record_mode = RR_RECORD_ARM;
        f.protocol = cameras[i];
        f.saved_stop = true;
        f.arm_at = 1;
        f.ready_at = 10;
        run_for(5000);
        assert(!f.review_osd && !f.saved_stop && !f.stops && f.starts == 1 && f.recording);
        reset(pin_b);
        f.settings.record_mode = RR_RECORD_ARM;
        f.protocol = cameras[i];
        f.saved_stop = true;
        run_for(2000);
        assert(!f.review_osd && !f.saved_stop && !f.stops && !f.starts);
    }
}
int main(void) {
    pin_a = pin_b = 0;
    assert(betaflight_bridge_start() == ESP_ERR_INVALID_ARG);
    pin_b = 18;
    assert(betaflight_bridge_start() == ESP_ERR_INVALID_ARG);
    pin_b = 1;
    assert(betaflight_bridge_start() == ESP_OK && betaflight_bridge_start() == ESP_ERR_INVALID_STATE);
    restart_with_unconfirmed_stop();
    const int pins[][2] = {{0,1},{18,19},{21,20}};
    for (unsigned b = 0; b < 3; ++b) for (int swapped = 0; swapped <= 1; ++swapped) {
        pin_a = pins[b][0]; pin_b = pins[b][1];
        int peer = swapped ? pin_a : pin_b;
        direction = swapped ? RR_UART_REVERSED : RR_UART_STANDARD;
        reset(peer); f.ambiguous = true; run_for(2700);
        assert(f.confirms && f.osd && f.starts && !f.listens);
        reset(peer); f.stuck_low = true; run_for(900); assert(!f.switches);
        reset(peer); f.fail_pull = true; run_for(900); assert(!f.switches);
        reset(peer); f.powered_at = INT64_MAX; run_for(900); assert(!f.switches);
        direction = swapped ? RR_UART_STANDARD : RR_UART_REVERSED;
        reset(peer); run_for(1500); assert(!f.switches && !f.listens && f.ticks);
        direction = RR_UART_AUTO;
        for (int minor = 47; minor <= 49; ++minor) {
            reset(peer); f.minor = minor; run_for(2700);
            assert(f.switches == 1 && f.confirms == 1 && f.osd && f.starts == 1 && f.stops == 1);
        }
        reset(peer); f.powered_at = 1500000; run_for(4800);
        assert(f.listens && f.switches == 1 && f.confirms && f.starts == 1 && f.stops == 1);
        reset(peer); f.us = ((int64_t)UINT32_MAX - 70) * 1000; f.high_start = true; run_for(2000);
        assert(f.confirms && !f.starts && !f.stops && f.saw_low_gate);
        reset(peer); f.refuse_start = true; run_for(2700);
        assert(f.saw_refused && f.starts == 1 && !f.stops && !f.recording && !f.saw_retry);
        reset(peer); f.settings.record_mode = RR_RECORD_ARM; f.arm_at = 3;
        f.ready_at = 14; f.refuse_start = true; run_for(25000);
        assert(f.saw_queued && f.saw_refused && f.saw_retry && f.starts == 2 && !f.stops);
        reset(peer); f.lose = true; f.recording = true; run_for(1750);
        assert(f.switches == 1 && f.api >= 2 && !f.stops);
        reset(peer); f.failsafe = true; run_for(2500); assert(f.osd && !f.starts && !f.stops);
        reset(peer); f.ambiguous = f.inject = true; f.stop_writes = true; run_for(1900);
        assert(f.active && f.switches == 1 && !f.api && !f.confirms);
        reset(peer); f.ambiguous = f.inject = f.stop_writes = true; f.exit_at = 1200000;
        run_for(4100);
        assert(f.switches == 1 && f.confirms && f.starts == 1 && f.stops == 1);
        for (int offset = 10; offset <= 900; offset += 10) {
            reset(peer); f.ambiguous = f.inject = f.stop_writes = true;
            f.hello_at = offset * 1000;
            run_for(11500);
            assert(f.active && f.switches == 1 && !f.api && !f.confirms);
        }
        for (int bad = 0; bad < 5; ++bad) {
            reset(peer); f.ambiguous = f.inject = f.stop_writes = true;
            rr_packet_t h = {.command = bad == 1 ? RR_REBOOT : RR_HELLO,
                .session = bad == 2 ? 0 : 42, .sequence = bad == 3 ? 1 : 0, .length = bad == 4 ? 1 : 0};
            uint8_t buf[21]; rr_encode(&h, buf); memcpy(f.hello, buf, 20);
            if (bad == 0) f.hello[19] ^= 1;
            run_for(1600); assert(!f.switches && !f.active);
        }
        reset(peer); f.noisy = true; run_for(1400); assert(f.listens && f.switches == 1 && f.confirms);
        reset(peer); f.stuck_low = true; f.stop_writes = true; run_for(1400); assert(!f.switches);
        reset(peer); f.powered_at = INT64_MAX; run_for(2100); assert(!f.switches && !f.api);
        reset(peer); f.fail_route = true; run_for(600); assert(!f.switches && !f.api);
        reset(peer); f.fail_pull = true; run_for(1100); assert(!f.switches && !f.api);
        reset(peer); f.bad_crc = true; run_for(3000); assert(f.api && !f.variants && !f.statuses);
        reset(peer); f.other = true; run_for(3000); assert(f.variants && !f.confirms && !f.osd);
        reset(peer); f.minor = 46; run_for(3000); assert(f.api && !f.variants && !f.statuses);
    }
    puts("UART direction: 3 pin pairs x 2 orientations, API 1.47-49, OSD, REC, reconnect, management and faults passed.");
}
