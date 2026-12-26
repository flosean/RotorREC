#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

typedef uint32_t TickType_t;
typedef int esp_gap_ble_cb_event_t;
typedef struct {
    struct { int status; } adv_data_raw_cmpl, adv_start_cmpl, adv_stop_cmpl;
} esp_ble_gap_cb_param_t;
typedef struct {
    int adv_int_min, adv_int_max, adv_type, own_addr_type, channel_map, adv_filter_policy;
} esp_ble_adv_params_t;
enum {
    ESP_OK = 0, ESP_BT_STATUS_SUCCESS = 0, ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT,
    ESP_GAP_BLE_ADV_START_COMPLETE_EVT, ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT,
    ADV_TYPE_NONCONN_IND, BLE_ADDR_TYPE_PUBLIC, ADV_CHNL_ALL, ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY
};
#define pdMS_TO_TICKS(t) (t)
#define ESP_LOGE(...) ((void)0)
static TickType_t now, began, ended;
static unsigned configs, starts, stops, refuse_stop;
static int queued_event, fail_event, drop_event;
static bool cancel, refuse_config, refuse_start;
static TickType_t xTaskGetTickCount(void) { return now; }
static void vTaskDelay(TickType_t t);
static int esp_ble_gap_config_adv_data_raw(uint8_t *data, size_t size)
{
    const uint8_t expected[] = {10,255,'W','K','P',0xfe,1,0x0a,0x17,0x23,0x18};
    assert(size == sizeof(expected) && !memcmp(data, expected, size));
    ++configs;
    if (refuse_config) return -1;
    queued_event = ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT;
    return ESP_OK;
}
static int esp_ble_gap_start_advertising(esp_ble_adv_params_t *p)
{
    assert(p->adv_int_min == 160 && p->adv_int_max == 160 &&
           p->adv_type == ADV_TYPE_NONCONN_IND && p->channel_map == ADV_CHNL_ALL &&
           p->own_addr_type == BLE_ADDR_TYPE_PUBLIC);
    ++starts;
    if (refuse_start) return -1;
    queued_event = ESP_GAP_BLE_ADV_START_COMPLETE_EVT;
    return ESP_OK;
}
static int esp_ble_gap_stop_advertising(void)
{
    ++stops;
    ended = now;
    if (stops <= refuse_stop) return -1;
    queued_event = ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT;
    return ESP_OK;
}
#include "../components/dji_camera_sdk/ble/dji_wake.c"

static void vTaskDelay(TickType_t t)
{
    now += t;
    int pending = queued_event;
    queued_event = 0;
    if (!pending || pending == drop_event) return;
    esp_ble_gap_cb_param_t p = {0};
    if (pending == ESP_GAP_BLE_ADV_START_COMPLETE_EVT) began = now;
    if (pending == fail_event) p.adv_data_raw_cmpl.status = p.adv_start_cmpl.status = p.adv_stop_cmpl.status = 1;
    dji_wake_gap(pending, &p);
}
static bool allowed(void) { return !cancel || now < 300; }
static void reset(void)
{
    radio = IDLE;
    stop_pending = false;
    now = began = ended = 0;
    configs = starts = stops = refuse_stop = 0;
    queued_event = fail_event = drop_event = 0;
    cancel = refuse_config = refuse_start = false;
}
int main(void)
{
    const uint8_t peer[] = {0x18,0x23,0x17,0x0a,1,0xfe,1};
    uint8_t invalid[7] = {0};
    assert(!dji_wake_broadcast(NULL, allowed) && !dji_wake_broadcast(invalid, allowed));
    memset(invalid, 255, 6);
    assert(!dji_wake_broadcast(invalid, allowed));
    invalid[0] = 1; invalid[6] = 2;
    assert(!dji_wake_broadcast(invalid, allowed) && !configs);
    now = UINT32_MAX - 500;
    assert(dji_wake_broadcast(peer, allowed) && ended - began == 2000 && stops == 1);
    assert(dji_wake_broadcast_count() == 1);
    assert(dji_wake_broadcast(peer, allowed) && starts == 2 && stops == 2);
    reset(); cancel = true;
    assert(dji_wake_broadcast(peer, allowed) && ended == 300 && stops == 1);
    assert(!dji_wake_broadcast(peer, allowed) && configs == 1);
    reset(); now = 280; cancel = true;
    assert(!dji_wake_broadcast(peer, allowed) && !starts);
    reset(); refuse_config = true;
    assert(!dji_wake_broadcast(peer, allowed) && !starts);
    reset(); fail_event = ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT;
    assert(!dji_wake_broadcast(peer, allowed) && !starts);
    reset(); refuse_start = true;
    assert(!dji_wake_broadcast(peer, allowed) && !stops);
    reset(); fail_event = ESP_GAP_BLE_ADV_START_COMPLETE_EVT;
    assert(!dji_wake_broadcast(peer, allowed) && stops == 1);
    reset(); drop_event = ESP_GAP_BLE_ADV_START_COMPLETE_EVT;
    assert(!dji_wake_broadcast(peer, allowed) && stops == 1 && radio == DISABLED);
    esp_ble_gap_cb_param_t p = {0};
    dji_wake_gap(drop_event, &p);
    assert(stops == 2 && !dji_wake_broadcast(peer, allowed));
    reset(); refuse_stop = 2;
    assert(dji_wake_broadcast(peer, allowed) && stops == 3 && !stop_pending);
    reset(); fail_event = ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT;
    assert(!dji_wake_broadcast(peer, allowed) && stops == 3 && stop_pending);
    fail_event = 0;
    dji_wake_retry_stop(); vTaskDelay(20); dji_wake_retry_stop();
    assert(!stop_pending && stops == 4 && !dji_wake_broadcast(peer, allowed));
    puts("DJI targeted wake GAP tests passed");
    return 0;
}
