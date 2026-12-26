/* SPDX-License-Identifier: MIT */
/*
 * Copyright (C) 2025 SZ DJI Technology Co., Ltd.
 *
 * All information contained herein is, and remains, the property of DJI.
 * The intellectual and technical concepts contained herein are proprietary
 * to DJI and may be covered by U.S. and foreign patents, patents in process,
 * and protected by trade secret or copyright law.  Dissemination of this
 * information, including but not limited to data and other proprietary
 * material(s) incorporated within the information, in any form, is strictly
 * prohibited without the express written consent of DJI.
 *
 * If you receive this source code without DJI’s authorization, you may not
 * further disseminate the information, and you must immediately remove the
 * source code and notify DJI of its removal. DJI reserves the right to pursue
 * legal actions against you for any loss(es) or damage(s) caused by your
 * failure to do so.
 */

#include <stdatomic.h>
#include <string.h>
#include "ble.h"
#include "dji_wake.h"
#include "nano_scan.h"
#include "camera_picker.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_bt.h"
#include "esp_gap_ble_api.h"
#include "esp_gattc_api.h"
#include "esp_bt_main.h"
#include "esp_gatt_common_api.h"

#define TAG "BLE"
#define LOCAL_MTU 500
#define NANO_MIN_MTU 80 // Largest identity reply is 77 bytes plus ATT overhead.

static bool s_nano;
static bool s_nano_ambiguous;

// The connection worker issues one setup request at a time. Only the GATT
// callback completes it, after the corresponding ATT write response.
enum { SETUP_IDLE, SUB_FFF4, SUB_FFF5, SUB_ACK, NANO_ENABLE, NANO_READY, SETUP_FAILED };
static atomic_int s_setup;
static uint16_t s_setup_cccd; // Used only on the GATT callback task.

void ble_select_nano(bool enabled) {
    s_nano = enabled;
}

static atomic_bool s_connecting;
static ble_notify_callback_t s_notify_cb;
static connect_logic_state_callback_t s_state_cb;

#define MIN_RSSI_THRESHOLD -80
static esp_bd_addr_t best_addr;
static esp_ble_addr_type_t best_addr_type = BLE_ADDR_TYPE_PUBLIC;
static int8_t best_rssi = -128;
static bool s_is_reconnecting;
static ble_diagnostics_t s_diagnostics = {.rssi = -128};
ble_profile_t s_ble_profile = {.gattc_if = ESP_GATT_IF_NONE};

#define REMOTE_TARGET_SERVICE_UUID   0xFFF0
#define REMOTE_LEGACY_CHAR_UUID      0xFFF3
#define REMOTE_NOTIFY_CHAR_UUID      0xFFF4
#define REMOTE_WRITE_CHAR_UUID       0xFFF5

static esp_bt_uuid_t s_filter_legacy_char_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid.uuid16 = REMOTE_LEGACY_CHAR_UUID,
};

static esp_bt_uuid_t s_filter_notify_char_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid.uuid16 = REMOTE_NOTIFY_CHAR_UUID,
};

static esp_bt_uuid_t s_filter_write_char_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid.uuid16 = REMOTE_WRITE_CHAR_UUID,
};

static esp_bt_uuid_t s_notify_descr_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid.uuid16 = ESP_GATT_UUID_CHAR_CLIENT_CONFIG,
};

static esp_ble_scan_params_t s_ble_scan_params = {
    .scan_type          = BLE_SCAN_TYPE_ACTIVE,
    .own_addr_type      = BLE_ADDR_TYPE_PUBLIC,
    .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
    .scan_interval      = 0x50,
    .scan_window        = 0x30,
    .scan_duplicate     = BLE_SCAN_DUPLICATE_DISABLE
};

/* Callback declarations */
static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param);
static void gattc_event_handler(esp_gattc_cb_event_t event,
                                esp_gatt_if_t gattc_if,
                                esp_ble_gattc_cb_param_t *param);

static void route_gap_event(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    dji_wake_gap(event, param);
    gap_event_handler(event, param);
}

static TimerHandle_t scan_timer;
static atomic_bool s_scan_finished;
static atomic_bool s_registered;

bool ble_client_registered(void) {
    return s_registered;
}
static atomic_bool s_scan_stop_requested;
static atomic_bool s_target_absent;
static bool s_target_type_conflict;

bool ble_reconnect_target_absent(void) {
    return ble_connect_attempt_finished() && s_target_absent;
}

bool ble_connect_attempt_finished(void) {
    return s_scan_finished && !s_connecting &&
           !s_ble_profile.connection_status.is_connected;
}

static void scan_stop_timer_callback(TimerHandle_t timer) {
    if (s_scan_finished || atomic_exchange(&s_scan_stop_requested, true)) return;
    esp_err_t ret = esp_ble_gap_stop_scanning();
    if (ret != ESP_OK) {
        s_scan_stop_requested = false;
        if (timer) s_scan_finished = true;
        ESP_LOGW(TAG, "Failed to stop scanning: %s", esp_err_to_name(ret));
    }
}

static esp_err_t trigger_scan_task(void) {
    s_scan_finished = false;
    s_target_type_conflict = false;
    s_scan_stop_requested = false;
    uint32_t scan_ms = s_is_reconnecting ? 1000 : 4000;
    ESP_LOGI(TAG, "esp_ble_gap_start_scanning...");
    /* The timer handles early stop. Bound the radio scan even if stop fails. */
    esp_err_t ret = esp_ble_gap_start_scanning(scan_ms / 1000 + 1);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start scanning: %s", esp_err_to_name(ret));
        return ret;
    }

    if (scan_timer == NULL) {
        scan_timer = xTimerCreate("scan_timer", pdMS_TO_TICKS(4000), pdFALSE,
                                  NULL, scan_stop_timer_callback);
    }
    if (scan_timer == NULL || xTimerChangePeriod(scan_timer, pdMS_TO_TICKS(scan_ms), 0) != pdPASS) {
        ESP_LOGE(TAG, "Failed to arm scan stop timer");
        esp_ble_gap_stop_scanning();
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t ble_init(void) {
    s_registered = false;
    esp_err_t ret = nvs_flash_init();
    if (ret != ESP_OK) return ret; // Never erase settings implicitly.

    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT));

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ret = esp_bt_controller_init(&bt_cfg);
    if (ret) {
        ESP_LOGE(TAG, "initialize controller failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (ret) {
        ESP_LOGE(TAG, "enable controller failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = esp_bluedroid_init();
    if (ret) {
        ESP_LOGE(TAG, "init bluedroid failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = esp_bluedroid_enable();
    if (ret) {
        ESP_LOGE(TAG, "enable bluedroid failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = esp_ble_gap_register_callback(route_gap_event);
    if (ret) {
        ESP_LOGE(TAG, "gap register error, err code = %x", ret);
        return ret;
    }

    ret = esp_ble_gattc_register_callback(gattc_event_handler);
    if (ret) {
        ESP_LOGE(TAG, "gattc register error, err code = %x", ret);
        return ret;
    }

    ret = esp_ble_gattc_app_register(0);
    if (ret) {
        ESP_LOGE(TAG, "gattc app register error, err code = %x", ret);
        return ret;
    }

    ret = esp_ble_gatt_set_local_mtu(LOCAL_MTU);
    if (s_nano && ret != ESP_OK) return ret;

    ESP_LOGI(TAG, "ble_init success!");
    return ESP_OK;
}

static bool valid_address(const esp_bd_addr_t address)
{
    static const esp_bd_addr_t empty = {0};
    return memcmp(address, empty, sizeof(empty)) != 0;
}

esp_err_t ble_start_scanning_and_connect(bool reconnect) {
    s_target_absent = false;
    if (reconnect && !valid_address(best_addr)) return ESP_ERR_INVALID_ARG;
    s_is_reconnecting = reconnect;
    s_scan_finished = false;
    s_nano_ambiguous = false;
    best_rssi = -128;
    if (!reconnect) {
        memset(best_addr, 0, sizeof(best_addr));
        best_addr_type = BLE_ADDR_TYPE_PUBLIC;
    }
    /* Listen for the full interval only on the first saved-peer scan. */
    static bool first_scan = true;
    s_ble_scan_params.scan_window = first_scan && reconnect ? s_ble_scan_params.scan_interval : 0x30;
    first_scan = false;
    return esp_ble_gap_set_scan_params(&s_ble_scan_params);
}

static void try_to_connect(esp_bd_addr_t addr) {
    if (s_connecting || !valid_address(addr)) return;
    s_connecting = true;
    ESP_LOGD(TAG, "ACTION2_DIAG connect address_type=%u", best_addr_type);
    esp_err_t open_result = esp_ble_gattc_open(s_ble_profile.gattc_if,
                       addr,
                       best_addr_type,
                       true);
    if (open_result != ESP_OK) {
        s_connecting = false;
        ESP_LOGW(TAG, "Could not start connection: %s", esp_err_to_name(open_result));
    }
}

void ble_set_reconnect_target(const uint8_t address[ESP_BD_ADDR_LEN], uint8_t address_type) {
    memcpy(best_addr, address, sizeof(best_addr));
    best_addr_type = (esp_ble_addr_type_t)address_type;
}

esp_err_t ble_cancel_pending_connect(void) {
    if (!s_connecting) {
        return ESP_OK;
    }

    esp_ble_gattc_cancel_open_params_t params = {
        .gattc_if = s_ble_profile.gattc_if,
    };
    memcpy(params.remote_bda, best_addr, sizeof(params.remote_bda));
    esp_err_t ret = esp_ble_gattc_cancel_open(&params);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to cancel pending connection: %s", esp_err_to_name(ret));
        return ret;
    }

    for (int i = 0; i < 50 && s_connecting; ++i) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (s_connecting) {
        ESP_LOGE(TAG, "Timed out cancelling pending connection");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t ble_disconnect(void) {
    if (!s_ble_profile.connection_status.is_connected) return ESP_OK;
    return esp_ble_gattc_close(s_ble_profile.gattc_if, s_ble_profile.conn_id);
}

esp_err_t ble_read(uint16_t conn_id, uint16_t handle) {
    if (!s_ble_profile.connection_status.is_connected) {
        ESP_LOGW(TAG, "Not connected, skip read");
        return ESP_FAIL;
    }
    esp_err_t ret = esp_ble_gattc_read_char(s_ble_profile.gattc_if,
                                            conn_id,
                                            handle,
                                            ESP_GATT_AUTH_REQ_NONE);
    if (ret) {
        ESP_LOGE(TAG, "read_char failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

esp_err_t ble_write_without_response(uint16_t conn_id, uint16_t handle, const uint8_t *data, size_t length) {
    if (!s_ble_profile.connection_status.is_connected) {
        ESP_LOGW(TAG, "Not connected, skip write_without_response");
        return ESP_FAIL;
    }
    if (s_nano && (conn_id != s_ble_profile.conn_id || !handle || handle != s_ble_profile.write_char_handle ||
                   s_diagnostics.mtu < NANO_MIN_MTU || length > (size_t)s_diagnostics.mtu - 3)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_nano && s_setup != NANO_READY) return ESP_ERR_INVALID_STATE;
    esp_err_t ret = esp_ble_gattc_write_char(s_ble_profile.gattc_if,
                                             conn_id,
                                             handle,
                                             length,
                                             (uint8_t *)data,
                                             ESP_GATT_WRITE_TYPE_NO_RSP,
                                             ESP_GATT_AUTH_REQ_NONE);
    if (ret) {
        ESP_LOGE(TAG, "write_char NO_RSP failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

static esp_err_t wait_for_setup_write(esp_err_t queued) {
    if (queued != ESP_OK) {
        s_setup = SETUP_FAILED;
        return queued;
    }
    const TickType_t start = xTaskGetTickCount();
    while (s_ble_profile.connection_status.is_connected) {
        int state = s_setup;
        if (state == SUB_ACK || state == NANO_READY) return ESP_OK;
        if (state == SETUP_FAILED) return ESP_FAIL;
        if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(3000)) {
            s_setup = SETUP_FAILED;
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(1);
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t ble_write_with_response(uint16_t conn_id, uint16_t handle, const uint8_t *data, size_t length) {
    if (!s_ble_profile.connection_status.is_connected) {
        ESP_LOGW(TAG, "Not connected, skip write_with_response");
        return ESP_FAIL;
    }
    if (s_nano) {
        if (conn_id != s_ble_profile.conn_id || !handle || handle != s_ble_profile.notify_char_handle) {
            return ESP_ERR_INVALID_ARG;
        }
        if (s_setup != SUB_ACK) return ESP_ERR_INVALID_STATE;
        s_setup = NANO_ENABLE;
    }
    esp_err_t ret = esp_ble_gattc_write_char(s_ble_profile.gattc_if,
                                             conn_id,
                                             handle,
                                             length,
                                             (uint8_t *)data,
                                             ESP_GATT_WRITE_TYPE_RSP,
                                             ESP_GATT_AUTH_REQ_NONE);
    if (ret) {
        ESP_LOGE(TAG, "write_char RSP failed: %s", esp_err_to_name(ret));
    }
    return s_nano ? wait_for_setup_write(ret) : ret;
}

esp_err_t ble_register_notify(uint16_t conn_id, uint16_t char_handle) {
    if (!s_ble_profile.connection_status.is_connected) {
        ESP_LOGW(TAG, "Not connected, skip register_notify");
        return ESP_FAIL;
    }
    if (conn_id != s_ble_profile.conn_id || !char_handle) return ESP_ERR_INVALID_STATE;
    if (!s_nano && char_handle != s_ble_profile.notify_char_handle) {
        /* Action 2 also requests optional diagnostics after primary setup. */
        return esp_ble_gattc_register_for_notify(s_ble_profile.gattc_if,
                                                  s_ble_profile.remote_bda, char_handle);
    }
    if (char_handle != s_ble_profile.notify_char_handle || !s_ble_profile.write_char_handle)
        return ESP_ERR_INVALID_STATE;
    /* A successful registration request does not yet enable notifications.
     * Wait for FFF4 before the first handshake, including on reconnect. */
    s_setup = SUB_FFF4;
    esp_err_t ret = wait_for_setup_write(esp_ble_gattc_register_for_notify(
        s_ble_profile.gattc_if, s_ble_profile.remote_bda, char_handle));
    if (ret != ESP_OK || !s_nano) return ret;
    s_setup = SUB_FFF5;
    return wait_for_setup_write(esp_ble_gattc_register_for_notify(
        s_ble_profile.gattc_if, s_ble_profile.remote_bda, s_ble_profile.write_char_handle));
}

void ble_set_notify_callback(ble_notify_callback_t cb) {
    s_notify_cb = cb;
}

void ble_set_state_callback(connect_logic_state_callback_t cb) {
    s_state_cb = cb;
}

void ble_get_diagnostics(ble_diagnostics_t *diagnostics) {
    if (diagnostics != NULL) {
        *diagnostics = s_diagnostics;
    }
}

static bool bsp_link_is_dji_camera_adv(esp_ble_gap_cb_param_t *scan_result) {
    const uint8_t *ble_adv = scan_result->scan_rst.ble_adv;
    size_t adv = scan_result->scan_rst.adv_data_len;
    size_t rsp = scan_result->scan_rst.scan_rsp_len;
    if (adv + rsp > sizeof(scan_result->scan_rst.ble_adv)) return false;
    if (s_nano) return nano_scan_matches(ble_adv, adv) || nano_scan_matches(ble_adv + adv, rsp);
    const int adv_len = (int)(adv + rsp);

    for (int i = 0; i < adv_len; ) {
        const uint8_t len = ble_adv[i];

        if (len == 0 || (i + len + 1) > adv_len) break;

        const uint8_t type = ble_adv[i+1];
        const uint8_t *data = &ble_adv[i+2];
        const uint8_t data_len = len - 1;

        if (type == ESP_BLE_AD_MANUFACTURER_SPECIFIC_TYPE && data_len >= 5 &&
            data[0] == 0xAA && data[1] == 0x08 && data[4] == 0xFA) return true;
        i += (len + 1);
    }
    return 0;
}

static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
    bool candidate = event == ESP_GAP_BLE_SCAN_RESULT_EVT &&
        param->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT && bsp_link_is_dji_camera_adv(param);
    if (picker_gap(event, param, candidate)) return;
    switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
        ESP_LOGI(TAG, "ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT");
        if (param->scan_param_cmpl.status != ESP_BT_STATUS_SUCCESS) {
            s_scan_finished = true;
            break;
        }
        if (trigger_scan_task() != ESP_OK) s_scan_finished = true;
        break;

    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
        if (param->scan_start_cmpl.status != ESP_BT_STATUS_SUCCESS) {
            if (scan_timer) xTimerStop(scan_timer, 0);
            s_scan_finished = true;
        }
        break;

    case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
        if (scan_timer) xTimerStop(scan_timer, 0);
        if (s_scan_finished || param->scan_stop_cmpl.status != ESP_BT_STATUS_SUCCESS) {
            s_scan_finished = true;
            break;
        }
        if (s_nano && !s_is_reconnecting && s_nano_ambiguous) {
            ESP_LOGW(TAG, "Multiple awake Nano cameras nearby; refusing to pair by signal strength");
        } else if (best_rssi > -128) {
            try_to_connect(best_addr);
        } else {
            /* Only an empty, successfully completed reconnect scan can lead
             * to wake. The wake packet cannot distinguish address types. */
            s_target_absent = s_is_reconnecting && !s_target_type_conflict;
            ESP_LOGW(TAG, "No suitable device found with sufficient signal strength");
        }
        s_is_reconnecting = false;
        s_scan_finished = true;
        break;

    case ESP_GAP_BLE_SCAN_RESULT_EVT: {
        esp_ble_gap_cb_param_t *r = param;
        if (!s_scan_finished && r->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) {
            if (s_is_reconnecting && best_addr_type != r->scan_rst.ble_addr_type &&
                !memcmp(best_addr, r->scan_rst.bda, sizeof(best_addr)))
                s_target_type_conflict = true;
            if (!candidate || !picker_matches(r->scan_rst.bda, r->scan_rst.ble_addr_type)) {
                break;
            }
            if (s_nano && !nano_same_peer(best_addr, best_addr_type, r->scan_rst.bda,
                                          r->scan_rst.ble_addr_type)) {
                if (s_is_reconnecting) break;
                if (best_rssi > -128 && r->scan_rst.rssi >= MIN_RSSI_THRESHOLD) {
                    s_nano_ambiguous = true;
                    break;
                }
            }
            if (s_is_reconnecting) {
                if (best_addr_type != r->scan_rst.ble_addr_type ||
                    memcmp(best_addr, r->scan_rst.bda, sizeof(best_addr)) != 0) break;
            } else if (r->scan_rst.rssi <= best_rssi || r->scan_rst.rssi < MIN_RSSI_THRESHOLD) {
                break;
            }
            memcpy(best_addr, r->scan_rst.bda, sizeof(best_addr));
            best_rssi = r->scan_rst.rssi;
            best_addr_type = r->scan_rst.ble_addr_type;
            s_diagnostics.rssi = best_rssi;
            s_diagnostics.address_type = best_addr_type;
            if (s_is_reconnecting) scan_stop_timer_callback(NULL);
        }
        break;
    }

    default:
        break;
    }
}

static uint16_t find_characteristic(esp_gatt_if_t gattc_if, esp_bt_uuid_t uuid, uint8_t required) {
    uint16_t count = 1;
    esp_gattc_char_elem_t item = {0};
    esp_gatt_status_t status = esp_ble_gattc_get_char_by_uuid(
        gattc_if, s_ble_profile.conn_id, s_ble_profile.service_start_handle,
        s_ble_profile.service_end_handle, uuid, &item, &count);
    if (status != ESP_GATT_OK || !count || (item.properties & required) != required) return 0;
    return item.char_handle;
}

static bool current_connection(uint16_t id) {
    return s_ble_profile.connection_status.is_connected && id == s_ble_profile.conn_id;
}

static void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if, esp_ble_gattc_cb_param_t *param) {
    switch (event) {
    case ESP_GATTC_REG_EVT: {
        if (param->reg.status == ESP_GATT_OK) {
            s_ble_profile.gattc_if = gattc_if;
            s_registered = true;
            ESP_LOGI(TAG, "GATTC register OK, app_id=%d, gattc_if=%d",
                     param->reg.app_id, gattc_if);
        } else {
            ESP_LOGE(TAG, "GATTC register failed, status=%d", param->reg.status);
        }
        break;
    }
    case ESP_GATTC_CONNECT_EVT: {
        if (!picker_matches(param->connect.remote_bda, param->connect.ble_addr_type) ||
            (s_nano && !nano_same_peer(best_addr, best_addr_type, param->connect.remote_bda,
                                     param->connect.ble_addr_type))) {
            esp_ble_gattc_close(gattc_if, param->connect.conn_id);
            break;
        }
        s_ble_profile.conn_id = param->connect.conn_id;
        s_ble_profile.connection_status.is_connected = true;
        memcpy(s_ble_profile.remote_bda, param->connect.remote_bda, sizeof(esp_bd_addr_t));
        ESP_LOGI(TAG, "Connected, conn_id=%d", s_ble_profile.conn_id);
        s_diagnostics.mtu = 0;
        s_diagnostics.target_service_found = false;

        ESP_LOGI(TAG, "Connect to camera MAC: %02X:%02X:%02X:%02X:%02X:%02X",
            param->connect.remote_bda[0],
            param->connect.remote_bda[1],
            param->connect.remote_bda[2],
            param->connect.remote_bda[3],
            param->connect.remote_bda[4],
            param->connect.remote_bda[5]);

        // Initiate MTU request
        // Request the MTU
        if (esp_ble_gattc_send_mtu_req(gattc_if, param->connect.conn_id) != ESP_OK && s_nano) {
            ble_disconnect();
        }
        break;
    }
    case ESP_GATTC_OPEN_EVT: {
        s_connecting = false;
        if (param->open.status != ESP_GATT_OK) {
            ESP_LOGE(TAG, "Open failed, status=%d", param->open.status);
            break;
        }
        ESP_LOGI(TAG, "Open success, MTU=%u", param->open.mtu);
        break;
    }
    case ESP_GATTC_CFG_MTU_EVT: {
        if (s_nano && !current_connection(param->cfg_mtu.conn_id)) break;
        if (param->cfg_mtu.status != ESP_GATT_OK) {
            ESP_LOGE(TAG, "Config MTU Error, status=%d", param->cfg_mtu.status);
        }
        ESP_LOGI(TAG, "MTU=%d", param->cfg_mtu.mtu);
        s_diagnostics.mtu = param->cfg_mtu.mtu;
        if (s_nano && (param->cfg_mtu.status != ESP_GATT_OK ||
                       s_diagnostics.mtu < NANO_MIN_MTU || s_diagnostics.mtu > LOCAL_MTU)) {
            ESP_LOGW(TAG, "Nano MTU negotiation failed");
            ble_disconnect();
            break;
        }

        // Start service discovery after MTU configuration
        if (esp_ble_gattc_search_service(gattc_if, param->cfg_mtu.conn_id, NULL) != ESP_OK && s_nano) {
            ble_disconnect();
        }
        break;
    }
    case ESP_GATTC_SEARCH_RES_EVT: {
        if (s_nano && !current_connection(param->search_res.conn_id)) break;
        if (param->search_res.srvc_id.uuid.len == ESP_UUID_LEN_16) {
            ESP_LOGD(TAG, "ACTION2_DIAG service uuid=0x%04x range=0x%04x-0x%04x",
                     param->search_res.srvc_id.uuid.uuid.uuid16,
                     param->search_res.start_handle, param->search_res.end_handle);
        } else {
            ESP_LOGD(TAG, "ACTION2_DIAG service uuid128 range=0x%04x-0x%04x",
                     param->search_res.start_handle, param->search_res.end_handle);
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, param->search_res.srvc_id.uuid.uuid.uuid128,
                                     ESP_UUID_LEN_128, ESP_LOG_DEBUG);
        }
        if ((param->search_res.srvc_id.uuid.len == ESP_UUID_LEN_16) &&
            (param->search_res.srvc_id.uuid.uuid.uuid16 == REMOTE_TARGET_SERVICE_UUID)) {
            s_diagnostics.target_service_found = true;
            s_ble_profile.service_start_handle = param->search_res.start_handle;
            s_ble_profile.service_end_handle   = param->search_res.end_handle;
            ESP_LOGI(TAG, "Service found: start=%d, end=%d",
                     s_ble_profile.service_start_handle,
                     s_ble_profile.service_end_handle);
        }
        break;
    }
    case ESP_GATTC_SEARCH_CMPL_EVT: {
        if (s_nano && !current_connection(param->search_cmpl.conn_id)) break;
        if (param->search_cmpl.status != ESP_GATT_OK || (s_nano && !s_diagnostics.target_service_found)) {
            ESP_LOGE(TAG, "Service search failed, status=%d", param->search_cmpl.status);
            if (s_nano) ble_disconnect();
            break;
        }
        ESP_LOGI(TAG, "Service search complete, next get char by UUID");

        s_ble_profile.notify_char_handle = find_characteristic(gattc_if, s_filter_notify_char_uuid,
            s_nano ? ESP_GATT_CHAR_PROP_BIT_NOTIFY | ESP_GATT_CHAR_PROP_BIT_WRITE : 0);
        s_ble_profile.read_char_handle = s_nano ? 0 : find_characteristic(gattc_if, s_filter_legacy_char_uuid, 0);
        s_ble_profile.write_char_handle = find_characteristic(gattc_if, s_filter_write_char_uuid,
            s_nano ? ESP_GATT_CHAR_PROP_BIT_NOTIFY | ESP_GATT_CHAR_PROP_BIT_WRITE_NR : 0);
        if (s_nano && (!s_ble_profile.notify_char_handle || !s_ble_profile.write_char_handle)) {
            ESP_LOGW(TAG, "Missing Nano FFF4/FFF5 characteristics or properties");
            ble_disconnect();
            break;
        }
        s_ble_profile.handle_discovery.notify_char_handle_found = s_ble_profile.notify_char_handle != 0;
        s_ble_profile.handle_discovery.write_char_handle_found = s_ble_profile.write_char_handle != 0;

        break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT: {
        bool required = s_nano || param->reg_for_notify.handle == s_ble_profile.notify_char_handle;
        if (required) {
            int state = s_setup;
            uint16_t expected = state == SUB_FFF4 ? s_ble_profile.notify_char_handle :
                                state == SUB_FFF5 ? s_ble_profile.write_char_handle : 0;
            if (!s_ble_profile.connection_status.is_connected || !expected ||
                expected != param->reg_for_notify.handle || s_setup_cccd) break;
        }
        if (param->reg_for_notify.status != ESP_GATT_OK) {
            ESP_LOGE(TAG, "Notify register failed, status=%d", param->reg_for_notify.status);
            if (required) s_setup = SETUP_FAILED;
            break;
        }
        ESP_LOGI(TAG, "Notify register success, handle=0x%x", param->reg_for_notify.handle);

        uint16_t count = 1;
        esp_gattc_descr_elem_t descr_elem = {0};
        esp_gatt_status_t status = esp_ble_gattc_get_descr_by_char_handle(
            gattc_if, s_ble_profile.conn_id, param->reg_for_notify.handle,
            s_notify_descr_uuid, &descr_elem, &count);
        if (status != ESP_GATT_OK || !count || !descr_elem.handle) {
            if (required) s_setup = SETUP_FAILED;
            break;
        }
        if (required) s_setup_cccd = descr_elem.handle;
        uint8_t notify_en[] = {1, 0};
        esp_err_t result = esp_ble_gattc_write_char_descr(
            gattc_if, s_ble_profile.conn_id, descr_elem.handle, sizeof(notify_en),
            notify_en, ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE);
        if (required && result != ESP_OK) {
            s_setup_cccd = 0;
            s_setup = SETUP_FAILED;
        }
        break;
    }
    case ESP_GATTC_NOTIFY_EVT: {
        // connect_logic installs the R SDK parser before discovery. Only pass
        // Nano traffic once its own handler has started the FFF4 value write.
        if (s_nano && s_setup != NANO_ENABLE && s_setup != NANO_READY) break;
        if (s_nano && (!current_connection(param->notify.conn_id) ||
                       memcmp(param->notify.remote_bda, s_ble_profile.remote_bda, ESP_BD_ADDR_LEN) ||
                       /* Subscribe both, but only FFF4 carries the incoming DUML stream. */
                       param->notify.handle != s_ble_profile.notify_char_handle)) break;
        ESP_LOGD(TAG, "ACTION2_DIAG RX notify handle=0x%04x len=%u indication=%u",
                 param->notify.handle, param->notify.value_len, param->notify.is_notify ? 0 : 1);
        ESP_LOG_BUFFER_HEX_LEVEL(TAG, param->notify.value, param->notify.value_len, ESP_LOG_DEBUG);
        if (s_notify_cb) {
            s_notify_cb(param->notify.value, param->notify.value_len);
        }

        break;
    }
    case ESP_GATTC_CANCEL_OPEN_EVT:
        s_connecting = false;
        ESP_LOGI(TAG, "Pending connection cancelled, status=%d", param->cancel_open.status);
        break;
    case ESP_GATTC_WRITE_CHAR_EVT:
        if (s_nano && current_connection(param->write.conn_id) &&
            param->write.handle == s_ble_profile.notify_char_handle) {
            int expected = NANO_ENABLE;
            atomic_compare_exchange_strong(&s_setup, &expected,
                param->write.status == ESP_GATT_OK ? NANO_READY : SETUP_FAILED);
        }
        ESP_LOGD(TAG, "ACTION2_DIAG write char handle=0x%04x status=%d offset=%u",
                 param->write.handle, param->write.status, param->write.offset);
        break;
    case ESP_GATTC_WRITE_DESCR_EVT:
        if (current_connection(param->write.conn_id) && s_setup_cccd &&
            param->write.handle == s_setup_cccd) {
            s_setup_cccd = 0;
            /* A late callback cannot revive a timed-out subscription. */
            int expected = s_setup;
            if (expected == SUB_FFF4 || expected == SUB_FFF5)
                atomic_compare_exchange_strong(&s_setup, &expected,
                    param->write.status == ESP_GATT_OK ? SUB_ACK : SETUP_FAILED);
        }
        ESP_LOGD(TAG, "ACTION2_DIAG write descriptor handle=0x%04x status=%d offset=%u",
                 param->write.handle, param->write.status, param->write.offset);
        break;
    case ESP_GATTC_READ_CHAR_EVT:
        ESP_LOGD(TAG, "ACTION2_DIAG read char handle=0x%04x status=%d len=%u",
                 param->read.handle, param->read.status, param->read.value_len);
        if (param->read.status == ESP_GATT_OK && param->read.value_len > 0) {
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, param->read.value, param->read.value_len, ESP_LOG_DEBUG);
        }
        break;
    case ESP_GATTC_DISCONNECT_EVT: {
        if (s_nano && (!current_connection(param->disconnect.conn_id) ||
                       memcmp(param->disconnect.remote_bda, s_ble_profile.remote_bda, ESP_BD_ADDR_LEN))) break;
        s_ble_profile.connection_status.is_connected = false;
        s_setup = SETUP_FAILED;
        s_setup_cccd = 0;
        if (s_nano) {
            if (s_ble_profile.notify_char_handle) {
                esp_ble_gattc_unregister_for_notify(gattc_if, s_ble_profile.remote_bda,
                                                   s_ble_profile.notify_char_handle);
            }
            if (s_ble_profile.write_char_handle) {
                esp_ble_gattc_unregister_for_notify(gattc_if, s_ble_profile.remote_bda,
                                                   s_ble_profile.write_char_handle);
            }
            s_ble_profile.notify_char_handle = 0;
            s_ble_profile.write_char_handle = 0;
            s_ble_profile.service_start_handle = 0;
            s_ble_profile.service_end_handle = 0;
        }
        s_ble_profile.handle_discovery.write_char_handle_found = false;
        s_ble_profile.handle_discovery.notify_char_handle_found = false;
        s_connecting = false;
        ESP_LOGI(TAG, "Disconnected, reason=0x%x", param->disconnect.reason);

        if (s_state_cb) {
            s_state_cb();
        }
        break;
    }
    default:
        break;
    }
}
