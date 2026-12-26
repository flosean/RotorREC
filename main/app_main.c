#include <assert.h>
#include "management/management.h"
#include "management/ground_wifi.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "esp_log.h"
#include "esp_app_desc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "betaflight/osd_messages.h"
#include "betaflight/bf_bridge.h"
#include "camera/camera_controller.h"
#include "platform/boot_button.h"
#ifdef CONFIG_BF_CAM_LCD
#include "platform/display.h"
#include "ui/dashboard.h"
#else
#include "ui/headless_status.h"
#include "ui/status_indicator.h"
#include "platform/status_led.h"
#endif

static const char *TAG = "QuadREC";

static void startup_timeout(void *unused)
{
    (void)unused;
    esp_restart();
}

void app_main(void)
{
    esp_timer_handle_t guard;
    const esp_timer_create_args_t guard_args = {.callback = startup_timeout, .name = "startup_guard"};
    ESP_ERROR_CHECK(esp_timer_create(&guard_args, &guard));
    ESP_ERROR_CHECK(esp_timer_start_once(guard, 20000000));
    esp_err_t storage_result = management_init();
    esp_err_t wifi_result = ground_wifi_init();
    bool wifi_mode = wifi_result == ESP_OK && ground_wifi_active();
    esp_err_t bf_result = wifi_mode ? ground_wifi_start() : betaflight_bridge_start();
    if (wifi_mode && bf_result != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi maintenance failed; restarting into normal mode: %s", esp_err_to_name(bf_result));
        /* ground_wifi_init already consumed the one-shot entry flag. */
        esp_restart();
        return;
    }
    if (bf_result != ESP_OK) ESP_LOGE(TAG, "UART management failed: %s", esp_err_to_name(bf_result));
    ESP_LOGI(TAG, "QuadREC %s", esp_app_get_description()->version);
    assert(betaflight_protocol_self_check());
#ifdef CONFIG_BF_CAM_LCD
    display_init();
    dashboard_init();
#else
    ESP_LOGI(TAG, "ESP32-C3: headless camera / Betaflight bridge; BOOT=GPIO9");
    esp_err_t led_result = status_led_init();
    if (led_result != ESP_OK) ESP_LOGE(TAG, "Status LED initialization failed: %s", esp_err_to_name(led_result));
#endif

    if (wifi_mode) {
#ifdef CONFIG_BF_CAM_LCD
        char ssid[33], password[17];
        if (ground_wifi_credentials(ssid, password) == ESP_OK) dashboard_wifi(ssid, password);
#endif
        boot_button_start(NULL, ground_wifi_exit_button, ground_wifi_exit_button);
    } else {
        if (storage_result == ESP_OK && wifi_result == ESP_OK && camera_controller_init() == ESP_OK)
            camera_controller_start();
        else ESP_LOGE(TAG, "Camera controller initialization failed");
        boot_button_start(camera_controller_short_press, management_button_pair, management_button_wifi);
    }
    bool checked = false;
    bool camera_ready_logged = false;
    unsigned startup_cycles = 0;

    while (true) {
        camera_controller_state_t state = {0};
        if (!wifi_mode) camera_controller_get_state(&state);
        if (!camera_ready_logged && !management_active() && !state.recording &&
            camera_can_set_recording(&state, true)) {
            camera_ready_logged = true;
            ESP_LOGI(TAG, "Camera ready to start recording: protocol=%u, uptime=%lld ms",
                     (unsigned)state.protocol, (long long)(esp_timer_get_time() / 1000));
        }
#ifdef CONFIG_BF_CAM_LCD
        if (!wifi_mode) dashboard_refresh(&state, management_active());
        display_process();
#else
        if (!wifi_mode) headless_status_refresh(&state);
        uint32_t time_ms = (uint32_t)(esp_timer_get_time() / 1000);
        status_indicator_t indicator = wifi_mode ? INDICATOR_WIFI : status_indicator_select(&state);
#ifdef CONFIG_BF_CAM_MINI_R4
        indicator_rgb_t pixel = status_indicator_r4_pixel(indicator, time_ms);
#else
        indicator_rgb_t pixel = status_indicator_pixel(indicator, time_ms);
#endif
        pixel = status_indicator_brightness(pixel, management_settings()->led_percent);
        status_led_set_rgb(pixel.red, pixel.green, pixel.blue);
#endif
        vTaskDelay(pdMS_TO_TICKS(50));
        if (!checked && ++startup_cycles >= 40) {
            esp_ota_img_states_t image_state;
            if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &image_state) == ESP_OK &&
                image_state == ESP_OTA_IMG_PENDING_VERIFY) {
                if (storage_result != ESP_OK || wifi_result != ESP_OK || bf_result != ESP_OK || !management_healthy()) {
                    esp_ota_mark_app_invalid_rollback_and_reboot();
                    esp_restart();
                }
                ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
            }
            esp_timer_stop(guard);
            esp_timer_delete(guard);
            checked = true;
        }
    }
}
