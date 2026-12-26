#include "dji_wake.h"
#include <stdatomic.h>
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#endif

/* Only the worker initiates a broadcast. In particular, a late GAP callback
 * cannot start advertising after its owner has abandoned the attempt. */
enum { IDLE, CONFIGURING, CONFIGURED, STARTING, ON_AIR, STOPPING, FAILED, DISABLED };
static atomic_int radio;
static atomic_bool stop_pending;
static atomic_uint broadcasts;
unsigned dji_wake_broadcast_count(void) { return broadcasts; }

void dji_wake_retry_stop(void)
{
    if (stop_pending) (void)esp_ble_gap_stop_advertising();
}

static void complete(int expected, int next, bool ok)
{
    atomic_compare_exchange_strong(&radio, &expected, ok ? next : FAILED);
}

void dji_wake_gap(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p)
{
    switch (event) {
    case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT:
        complete(CONFIGURING, CONFIGURED, p->adv_data_raw_cmpl.status == ESP_BT_STATUS_SUCCESS);
        break;
    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
        complete(STARTING, ON_AIR, p->adv_start_cmpl.status == ESP_BT_STATUS_SUCCESS);
        if (radio == DISABLED && p->adv_start_cmpl.status == ESP_BT_STATUS_SUCCESS) {
            stop_pending = true;
            dji_wake_retry_stop();
        }
        break;
    case ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT:
        if (p->adv_stop_cmpl.status == ESP_BT_STATUS_SUCCESS) stop_pending = false;
        complete(STOPPING, IDLE, p->adv_stop_cmpl.status == ESP_BT_STATUS_SUCCESS);
        break;
    default: break;
    }
}

static bool wait_for(int pending, int done)
{
    for (unsigned i = 0; i < 25 && radio == pending; ++i) vTaskDelay(pdMS_TO_TICKS(20));
    return radio == done;
}

bool dji_wake_broadcast(const uint8_t peer[7], bool (*allowed)(void))
{
    if (!dji_wake_peer_valid(peer) || !allowed()) return false;
    int idle = IDLE;
    if (!atomic_compare_exchange_strong(&radio, &idle, CONFIGURING)) return false;

    /* DJI R SDK 001A. No name, services, scan response or connection offer. */
    uint8_t data[11] = {10, 0xff, 'W', 'K', 'P'};
    for (unsigned i = 0; i < 6; ++i) data[5 + i] = peer[5 - i];
    esp_ble_adv_params_t params = {
        .adv_int_min = 0xa0, .adv_int_max = 0xa0,
        .adv_type = ADV_TYPE_NONCONN_IND, .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .channel_map = ADV_CHNL_ALL, .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY
    };
    if (esp_ble_gap_config_adv_data_raw(data, sizeof(data)) != ESP_OK ||
        !wait_for(CONFIGURING, CONFIGURED) || !allowed()) {
        radio = DISABLED;
        return false;
    }
    radio = STARTING;
    if (esp_ble_gap_start_advertising(&params) != ESP_OK) {
        radio = DISABLED;
        return false;
    }
    bool started = wait_for(STARTING, ON_AIR);
    if (started) atomic_fetch_add(&broadcasts, 1);
    TickType_t start = xTaskGetTickCount();
    while (started && allowed() && (TickType_t)(xTaskGetTickCount() - start) < pdMS_TO_TICKS(2000))
        vTaskDelay(pdMS_TO_TICKS(20));

    /* Also stop on start timeout. Avoid reusing an uncertain callback state. */
    stop_pending = true;
    for (unsigned retry = 0; retry < 3; ++retry) {
        radio = STOPPING;
        if (esp_ble_gap_stop_advertising() == ESP_OK && wait_for(STOPPING, IDLE)) {
            if (!started) radio = DISABLED;
            return started;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    radio = DISABLED;
    ESP_LOGE("DJI wake", "Could not confirm advertising stopped");
    return false;
}
