#ifndef RR_HOST_TEST
#include "bf_bridge.h"
#include "esp_rom_sys.h"
#include "sdkconfig.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif
#include "management/management.h"

#include <string.h>
#include "camera/camera_controller.h"
#include "bf_control.h"
#include "msp_v2.h"
#include "osd_messages.h"

static const char *TAG = "BF_BRIDGE";
#define BF_UART UART_NUM_1
#define BF_RESPONSE_MS 150
#define DEFAULT_TX CONFIG_BF_CAM_UART_TX_GPIO
#define DEFAULT_RX CONFIG_BF_CAM_UART_RX_GPIO

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* An idle FC transmitter normally holds its line high against a weak pull-down.
 * An undriven input follows both weak pulls. Never probe by driving both ways. */
static esp_err_t release_pair(void)
{
    const gpio_config_t inputs = {
        .pin_bit_mask = (1ULL << DEFAULT_TX) | (1ULL << DEFAULT_RX),
        .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE, .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&inputs);
}

static int pair_levels(void)
{
    return gpio_get_level(DEFAULT_TX) | (gpio_get_level(DEFAULT_RX) << 1);
}

enum { BOTH_HIGH = -2 };
static int sense_rx(void)
{
    int previous = 0;
    for (unsigned i = 0; i < 3; ++i) {
        esp_rom_delay_us(100);
        if (pair_levels() != 3) return -1;
        if (gpio_set_pull_mode(DEFAULT_TX, GPIO_PULLDOWN_ONLY) != ESP_OK ||
            gpio_set_pull_mode(DEFAULT_RX, GPIO_PULLDOWN_ONLY) != ESP_OK) return -1;
        esp_rom_delay_us(100);
        int levels = pair_levels();
        esp_rom_delay_us(60);
        bool stable = levels == pair_levels();
        if (gpio_set_pull_mode(DEFAULT_TX, GPIO_PULLUP_ONLY) != ESP_OK ||
            gpio_set_pull_mode(DEFAULT_RX, GPIO_PULLUP_ONLY) != ESP_OK) return -1;
        if (!stable || !levels || (i && previous != levels)) return -1;
        previous = levels;
        vTaskDelay(1);
    }
    if (pair_levels() != 3) return -1;
    if (previous == 3) return BOTH_HIGH;
    return previous == 1 ? DEFAULT_TX : DEFAULT_RX;
}

/* Some receivers also hold the line high. Listen on alternating pins for a
 * complete management HELLO. Never join frames across pins or dispatch data
 * (including update commands) until we have selected a return path. */
static bool listen_hello(int rx, uint8_t hello[20])
{
    if (uart_set_pin(BF_UART, UART_PIN_NO_CHANGE, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK ||
        uart_flush_input(BF_UART) != ESP_OK) return false;
    rr_parser_t parser = {0};
    rr_packet_t packet;
    uint32_t start = now_ms();
    /* Stagger the two receive windows against 5 s HELLO retries. */
    /* Give a fragmented frame at the boundary time to complete on this
     * pin. A noisy line still cannot keep us from checking the other pin. */
    while ((uint32_t)(now_ms() - start) < (parser.used ? 490U : 430U)) {
        uint8_t bytes[64];
        int count = uart_read_bytes(BF_UART, bytes, sizeof(bytes), pdMS_TO_TICKS(10));
        management_tick();
        for (int i = 0; i < count; ++i) {
            if (rr_feed(&parser, bytes[i], &packet) && packet.command == RR_HELLO &&
                packet.session && !packet.sequence && !packet.length)
                return rr_encode(&packet, hello) == 20;
        }
    }
    return false;
}

/* The bridge task exclusively owns the pins. A confirmed route lasts until
 * reboot, including across MSP silence, camera operations and OTA sessions. */
static bool route_uart(int *listen_pin, int *selected_rx)
{
    if (uart_wait_tx_done(BF_UART, pdMS_TO_TICKS(150)) != ESP_OK || release_pair() != ESP_OK)
        return false;
    int rx = sense_rx();
    uint32_t uart_mode = management_uart_direction();
    if (uart_mode != RR_UART_AUTO) {
        int fixed = uart_mode == RR_UART_STANDARD ? DEFAULT_RX : DEFAULT_TX;
        /* Only override a stable tie. Never drive a detected peer TX or a low line. */
        if (rx != BOTH_HIGH && rx != fixed) return false;
        rx = fixed;
    }
    uint8_t hello[20];
    bool passive = rx < 0;
    if (passive) {
        rx = *listen_pin;
        *listen_pin = rx == DEFAULT_RX ? DEFAULT_TX : DEFAULT_RX;
        if (release_pair() != ESP_OK || !listen_hello(rx, hello) || pair_levels() != 3) return false;
    }
    int tx = rx == DEFAULT_RX ? DEFAULT_TX : DEFAULT_RX;
    if (uart_flush_input(BF_UART) != ESP_OK ||
        uart_set_pin(BF_UART, tx, rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        release_pair();
        return false;
    }
    *selected_rx = rx;
    management_observe_uart(tx, rx, rx != DEFAULT_RX, false);
    ESP_LOGI(TAG, "UART1 TX=%d RX=%d (%s, %s)", tx, rx, rx == DEFAULT_RX ? "normal" : "swapped",
             passive ? "management HELLO" : "checking MSP");
    if (passive) {
        for (unsigned i = 0; i < sizeof(hello); ++i) management_feed(hello[i]);
    }
    return true;
}

/* The only FC write permitted is volatile OSD text. No RC, ARM, config or EEPROM writes. */
static bool command_allowed(uint16_t command)
{
    return command == MSP_API_VERSION || command == MSP_FC_VARIANT ||
        command == MSP_BOXIDS || command == MSP_STATUS || command == MSP_V2_SET_TEXT;
}

static bool exchange(uint16_t command, const uint8_t *frame, size_t length, msp_v2_reply_t *reply)
{
    if (management_active() || !command_allowed(command) || length == 0) return false;
    if (uart_write_bytes(BF_UART, frame, length) != (int)length) return false;
    msp_v2_parser_t parser = {0};
    uint32_t start = now_ms();
    while ((uint32_t)(now_ms() - start) < BF_RESPONSE_MS) {
        uint8_t data[64];
        int count = uart_read_bytes(BF_UART, data, sizeof(data), pdMS_TO_TICKS(10));
        bool found = false;
        for (int i = 0; i < count; ++i) {
            management_feed(data[i]);
            if (!found && msp_v2_parser_feed(&parser, data[i], reply) && reply->command == command) found = true;
        }
        management_tick();
        if (management_active()) return false;
        if (found) return true;
    }
    return false;
}

/* One UART reader for both MSP and management, including disconnected waits. */
static void service_for(uint32_t duration_ms)
{
    uint32_t start = now_ms();
    do {
        uint8_t data[128];
        int count = uart_read_bytes(BF_UART, data, sizeof(data), pdMS_TO_TICKS(10));
        for (int i = 0; i < count; ++i) management_feed(data[i]);
        management_tick();
    } while ((uint32_t)(now_ms() - start) < duration_ms);
}

static bool query(uint16_t command, msp_v2_reply_t *reply)
{
    uint8_t frame[9];
    size_t length = msp_v2_build_request(command, NULL, 0, frame, sizeof(frame));
    return exchange(command, frame, length, reply) && !reply->error;
}

static bool query_mode_page(uint8_t page, uint8_t ids[32], size_t *count)
{
    uint8_t frame[10];
    msp_v2_reply_t reply;
    size_t length = msp_v2_build_request(MSP_BOXIDS, &page, 1, frame, sizeof(frame));
    if (!exchange(MSP_BOXIDS, frame, length, &reply) || reply.error || reply.length > 32) return false;
    *count = reply.length;
    memcpy(ids, reply.payload, *count);
    return true;
}

static void bridge_task(void *argument)
{
    (void)argument;
    bool connected = false;
    bool map_valid = false;
    bool osd_supported = true;
    const rr_settings_t *settings = management_settings();
    unsigned osd_count = settings->owns_extra_lines ? 4 : 2;
    bool osd_acked[4] = {0};
    bool osd_attempted[4] = {0};
    uint32_t osd_attempt_ms[4] = {0};
    char osd_sent[4][17] = {{0}};
    bf_osd_state_t osd_state = {0};
    bf_mode_map_t map = { .mode_bit = -1, .failsafe_bit = -1 };
    bf_mode_map_t ground_map = {.mode_bit = -1, .failsafe_bit = -1, .arm_bit = -1};
    bool ground_map_valid = false;
    bf_automation_t policy = {0};
    uint32_t manual_sequence = 0;
    bool restore_stop = true;
    msp_v2_reply_t reply;
    uint32_t map_ms = 0;
    unsigned failures = 0;
    bool last_input_valid = false;
    int listen_pin = DEFAULT_RX, selected_rx = -1;
    bool locked = false, waiting = false;

    for (;;) {
        uint32_t cycle_start = now_ms();
        /* Consume the reset even when HELLO and EXIT arrived in the same read. */
        bool active = management_active();
        if (management_take_control_reset() || active) {
            locked = selected_rx >= 0;
            connected = false; map_valid = false; last_input_valid = false;
            policy = (bf_automation_t){0};
            camera_controller_stop_status(0, false, 0);
            restore_stop = true;
        }
        if (active) {
            service_for(20);
            continue;
        }
        if (!locked) {
            management_tick();
            if (!route_uart(&listen_pin, &selected_rx)) {
                if (!waiting) ESP_LOGW(TAG, "UART direction unknown. Waiting for FC power or a management HELLO");
                waiting = true;
                vTaskDelay(pdMS_TO_TICKS(20));
                continue;
            }
            waiting = false;
            if (management_active()) continue;
        }
        if (restore_stop) {
            bool pending;
            uint8_t unused_delay;
            esp_err_t saved = management_stop_load(&pending, &unused_delay);
            if (saved == ESP_OK) {
                /* Neither the protocol nor elapsed seconds identify a clip.
                 * A late NVS read must not replace newer flight/manual input. */
                policy.stop_review = pending && !policy.intent_valid && !policy.manual_override;
                restore_stop = false;
            } else ESP_LOGW(TAG, "Could not load pending stop: %s", esp_err_to_name(saved));
        }
        if (!connected) {
            /* Keep legitimate queued intents across UART reconnection. The
             * policy suppresses commands until valid FC state returns. */
            if (!query(MSP_API_VERSION, &reply) || !bf_api_supported(reply.payload, reply.length)) {
                ESP_LOGW(TAG, "Waiting for MSP API 1.47+ on UART1 (no camera automation)");
                service_for(2000);
                continue;
            }
            unsigned api_minor = reply.payload[2];
            if (!query(MSP_FC_VARIANT, &reply) || reply.length != 4 ||
                memcmp(reply.payload, "BTFL", 4) != 0) {
                ESP_LOGW(TAG, "FC variant is unavailable or not Betaflight; control disabled");
                service_for(2000);
                continue;
            }
            connected = true;
            locked = true;
            management_observe_uart(selected_rx == DEFAULT_RX ? DEFAULT_TX : DEFAULT_RX,
                                    selected_rx, selected_rx != DEFAULT_RX, true);
            management_fc_state(false, false, false);
            failures = 0;
            osd_supported = true;
            memset(osd_acked, 0, sizeof(osd_acked));
            memset(osd_attempted, 0, sizeof(osd_attempted));
            map_ms = now_ms() - 5000;
            ESP_LOGI(TAG, "Betaflight API 1.%u connected; recording mode=%u, USER%u input", api_minor,
                     (unsigned)settings->record_mode, (unsigned)(settings->user_mode_id - 39));
        }

        if ((uint32_t)(now_ms() - map_ms) >= 5000) {
            bf_mode_map_t next_map;
            uint8_t selected = settings->record_mode == RR_RECORD_ARM || settings->record_mode == RR_RECORD_OFF
                ? 0 : settings->user_mode_id;
            bool next_valid = bf_mode_map_read(&next_map, selected, query_mode_page);
            if (!next_valid || !map_valid || next_map.mode_bit != map.mode_bit ||
                next_map.failsafe_bit != map.failsafe_bit || next_map.arm_bit != map.arm_bit) {
                policy.user = (bf_record_policy_t){0};
                policy.arm_sample_valid = false;
            }
            if (!next_valid || !map_valid || next_map.failsafe_bit != map.failsafe_bit ||
                memcmp(next_map.user_bits, map.user_bits, sizeof(map.user_bits)) != 0)
                policy.hilight = (bf_record_policy_t){0};
            map_valid = next_valid;
            if (map_valid) map = next_map;
            else ESP_LOGW(TAG, "Selected control / FAILSAFE map unavailable; OSD only");
            /* Maintenance must observe ARM even if the selected USER is absent. */
            if (map_valid && map.arm_bit >= 0) {
                ground_map = map; ground_map.mode_bit = map.arm_bit; ground_map_valid = true;
            } else ground_map_valid = bf_mode_map_read(&ground_map, 0, query_mode_page);
            map_ms = now_ms();
        }

        bool status_ok = query(MSP_STATUS, &reply);
        bf_mode_status_t mode = {0};
        bool mapped = status_ok && map_valid && bf_mode_status_parse(&map, reply.payload, reply.length, &mode);
        bool input_valid = !settings->link_paused && mapped && !mode.failsafe;
        bf_mode_status_t ground = {0};
        bool ground_valid = status_ok && ground_map_valid &&
            bf_mode_status_parse(&ground_map, reply.payload, reply.length, &ground) && ground.arm_valid;
        management_fc_state(ground_valid, ground.armed, ground.failsafe);
        camera_controller_state_t camera;
        camera_controller_get_state(&camera);
        bool manual = camera.manual_command_sequence != manual_sequence;
        if (manual) {
            manual_sequence = camera.manual_command_sequence;
            if (camera.manual_pairing) policy = (bf_automation_t){0};
            else bf_automation_manual(&policy, now_ms(), camera.manual_record_target);
        }
        bf_record_action_t action = bf_automation_step(&policy, now_ms(), input_valid, &mode, settings, &camera);
        camera.stop_delay_remaining = bf_stop_delay_remaining(&policy, now_ms(), settings);
        camera.stop_review = policy.stop_review;
        bool pending_stop = policy.intent_valid && !policy.target;
        bool uses_user = settings->record_mode != RR_RECORD_ARM && settings->record_mode != RR_RECORD_OFF;
        rr_control_sample_t observation = {
            .received = status_ok, .mapped = mapped,
            .failsafe = mode.failsafe || (ground_valid && ground.failsafe),
            .armed = ground_valid ? ground.armed : -1,
            .user = mapped && uses_user ? mode.active : -1,
            .waiting_low = input_valid && uses_user && !policy.user.low_seen,
            .pending_stop = pending_stop,
            .pending_start = (policy.user.pending && policy.user.stable) ||
                (policy.intent_valid && policy.target && (!camera.recording_valid || !camera.recording)),
            .button_blocked = policy.button_blocked,
            .start_retry = policy.start_retry,
            .manual_override = policy.manual_override && !policy.target,
            .countdown = policy.stop_delay_active,
            .request = action != BF_RECORD_NONE ? action == BF_RECORD_START :
                manual && !camera.manual_pairing ? camera.manual_record_target : -1,
        };
        camera_controller_stop_status(camera.stop_delay_remaining, policy.stop_review, manual_sequence);
        if (!restore_stop) {
            esp_err_t saved = camera_controller_persist_stop(pending_stop || policy.stop_review,
                                                             camera.stop_delay_remaining, manual_sequence);
            if (saved != ESP_OK) ESP_LOGW(TAG, "Pending stop persistence failed: %s", esp_err_to_name(saved));
        }
        if (input_valid != last_input_valid) {
            ESP_LOGI(TAG, "Control input %s%s", input_valid ? "valid" : "inhibited",
                     input_valid ? (settings->record_mode == RR_RECORD_ARM ? "; ARM state ready" :
                         settings->record_mode == RR_RECORD_OFF ? "; monitoring only" : "; set USER input LOW before use")
                         : "; camera recording is unchanged");
            last_input_valid = input_valid;
        }
        bf_mode_status_t tag = {0};
        bool tag_valid = false;
        if (input_valid && settings->hilight_user && action == BF_RECORD_NONE) {
            bf_mode_map_t tag_map = map;
            tag_map.mode_bit = map.user_bits[settings->hilight_user - 1];
            tag_valid = bf_mode_status_parse(&tag_map, reply.payload, reply.length, &tag) && !tag.failsafe;
        }
        if (bf_hilight_step(&policy, now_ms(), tag_valid, tag.active, settings, &camera)) {
            esp_err_t result = camera_controller_request_hilight();
            ESP_LOGI(TAG, "GoPro HiLight request: %s", esp_err_to_name(result));
        }
        if (action != BF_RECORD_NONE) {
            esp_err_t result = camera_controller_automate_recording(action == BF_RECORD_START, manual_sequence);
            observation.refused = result != ESP_OK;
            ESP_LOGI(TAG, "Flight control -> camera %s: %s (watch actual OSD status)",
                     action == BF_RECORD_START ? "START" : "STOP", esp_err_to_name(result));
        }
        management_observe_control(observation, &camera);
        if (!status_ok) {
            if (++failures >= 3) {
                connected = false;
                map_valid = false;
                ESP_LOGW(TAG, "MSP link lost; re-handshaking, never stopping camera on UART loss");
            }
        } else {
            failures = 0;
        }

        if (connected && status_ok && osd_supported) {
            char desired[4][17];
            bf_camera_osd_layout(&camera, settings, &osd_state, management_osd_layout(), desired);
            for (unsigned line = 0; line < osd_count; ++line) {
                if (osd_acked[line] && strcmp(desired[line], osd_sent[line]) == 0 &&
                    (uint32_t)(now_ms() - osd_attempt_ms[line]) < 5000) continue;
                if (osd_attempted[line] && (uint32_t)(now_ms() - osd_attempt_ms[line]) < 500) continue;
                uint8_t frame[BETAFLIGHT_OSD_MAX_FRAME_LENGTH];
                size_t length = betaflight_osd_build_custom_message((uint8_t)line, desired[line], frame, sizeof(frame));
                osd_attempted[line] = true;
                osd_attempt_ms[line] = now_ms();
                /* A lost ACK may still mean FC applied the text. Never trust the old cache. */
                osd_acked[line] = false;
                if (exchange(MSP_V2_SET_TEXT, frame, length, &reply)) {
                    if (reply.error) {
                        management_observe_osd(false, true);
                        osd_supported = false;
                        ESP_LOGW(TAG, "FC rejected custom OSD text; camera control remains available");
                        break;
                    }
                    memcpy(osd_sent[line], desired[line], sizeof(osd_sent[line]));
                    osd_acked[line] = true;
                    management_observe_osd(true, false);
                } else management_observe_osd(false, false);
            }
        }
        uint32_t elapsed = now_ms() - cycle_start;
        service_for(elapsed < 100 ? 100 - elapsed : 10);
    }
}

static bool board_uart_pin_safe(int pin)
{
#if defined(CONFIG_BF_CAM_MINI_R4)
    /* Only J1 carries UART. GPIO4/10 are LEDs, GPIO18/19 belong to USB. */
    return pin == 20 || pin == 21;
#elif CONFIG_IDF_TARGET_ESP32C3
    if (pin == CONFIG_BF_CAM_LED_GPIO) return false;
    /* C3-Zero: avoid straps 2/8/9, RGB 10, flash 12..17, USB 18/19, unexposed 11. */
    return pin == 0 || pin == 1 || pin == 3 || pin == 4 || pin == 5 || pin == 6 ||
        pin == 7 || pin == 20 || pin == 21;
#else
    /* Exclude LCD, SD, RGB LED, BOOT, USB and strap pins on Waveshare C6 LCD 1.47. */
    return pin == 0 || pin == 1 || pin == 2 || pin == 3 || pin == 10 || pin == 11 ||
        pin == 16 || pin == 17 || pin == 18 || pin == 19 || pin == 20;
#endif
}

esp_err_t betaflight_bridge_start(void)
{
    static bool started;
    if (started) return ESP_ERR_INVALID_STATE;
    int tx = CONFIG_BF_CAM_UART_TX_GPIO;
    int rx = CONFIG_BF_CAM_UART_RX_GPIO;
    if (tx == rx || !board_uart_pin_safe(tx) || !board_uart_pin_safe(rx) ||
        !GPIO_IS_VALID_OUTPUT_GPIO(tx) || !GPIO_IS_VALID_OUTPUT_GPIO(rx)) return ESP_ERR_INVALID_ARG;
    uart_config_t config = {
        .baud_rate = CONFIG_BF_CAM_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t result = uart_param_config(BF_UART, &config);
    if (result != ESP_OK) return result;
    result = release_pair();
    if (result != ESP_OK) return result;
    result = uart_driver_install(BF_UART, 4096, 2048, 0, NULL, 0);
    if (result != ESP_OK) return result;
    if (xTaskCreate(bridge_task, "bf_bridge", 8192, NULL, 4, NULL) != pdPASS) {
        uart_driver_delete(BF_UART);
        return ESP_ERR_NO_MEM;
    }
    started = true;
    ESP_LOGI(TAG, "MSPv2 UART1 auto GPIO%d/%d baud=%d; no flight-setting writes", tx, rx, CONFIG_BF_CAM_UART_BAUD);
    return ESP_OK;
}
