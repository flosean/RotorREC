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

#include <string.h>
#include <stdatomic.h>
#ifdef RR_CONNECT_HOST_TEST
#include "dji_connect_test_platform.h"
#else
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "ble.h"
#include "data.h"
#include "enums_logic.h"
#include "connect_logic.h"
#include "command_logic.h"
#include "dji_protocol_data_structures.h"
#endif

#define TAG "LOGIC_CONNECT"

static _Atomic(connect_state_t) connect_state = BLE_NOT_INIT;

connect_state_t connect_logic_get_state(void) {
    return connect_state;
}

void receive_camera_disconnect_handler(void) {
    /* Never wait for scan/GATT events inside the Bluetooth callback. The
     * application reconnect worker must restore the protocol, not just BLE. */
    connect_state = BLE_INIT_COMPLETE;
    data_disconnected();
}

int connect_logic_ble_init(void) {
    esp_err_t ret = ble_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize BLE, error: %s", esp_err_to_name(ret));
        return -1;
    }

    connect_state = BLE_INIT_COMPLETE;
    ESP_LOGI(TAG, "BLE init successfully");
    return 0;
}

/* Poll promptly during a normal handshake, then back off for slow peers. */
static unsigned poll_interval_ms(unsigned elapsed_ms) {
    return elapsed_ms < 500 ? 20 : 100;
}

int connect_logic_ble_connect(bool is_reconnecting) {
    connect_state = BLE_SEARCHING;

    ble_set_notify_callback(receive_camera_notify_handler);
    ble_set_state_callback(receive_camera_disconnect_handler);

    esp_err_t ret = ble_start_scanning_and_connect(is_reconnecting);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start scanning and connect, error: 0x%x", ret);
        connect_state = BLE_INIT_COMPLETE;
        return -1;
    }

    ESP_LOGI(TAG, "Waiting up to 30s for BLE to connect...");
    for (unsigned ms = 0; ms < 30000 && !s_ble_profile.connection_status.is_connected; ms += poll_interval_ms(ms)) {
        if (ble_connect_attempt_finished()) {
            ESP_LOGI(TAG, "Scan/open finished without connection; retry promptly");
            connect_state = BLE_INIT_COMPLETE;
            return -1;
        }
        vTaskDelay(pdMS_TO_TICKS(poll_interval_ms(ms)));
    }
    if (!s_ble_profile.connection_status.is_connected) {
        ESP_LOGW(TAG, "BLE connection timed out");
        esp_err_t cancel_result = ble_cancel_pending_connect();
        if (cancel_result != ESP_OK) {
            ESP_LOGE(TAG, "Could not cancel timed-out BLE connection: %s",
                     esp_err_to_name(cancel_result));
        }
        connect_state = BLE_INIT_COMPLETE;
        return -1;
    }

    ESP_LOGI(TAG, "Waiting up to 30s for characteristic handles discovery...");
    bool handles_found = false;
    for (unsigned ms = 0; ms < 30000; ms += poll_interval_ms(ms)) {
        if (!s_ble_profile.connection_status.is_connected) {
            ESP_LOGW(TAG, "Link lost during service discovery; retry immediately");
            connect_state = BLE_INIT_COMPLETE;
            return -1;
        }
        if (s_ble_profile.handle_discovery.notify_char_handle_found &&
            s_ble_profile.handle_discovery.write_char_handle_found) {
            ESP_LOGI(TAG, "Required characteristic handles found");
            handles_found = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(poll_interval_ms(ms)));
    }
    if (!handles_found) {
        ESP_LOGW(TAG, "Characteristic handles not found within timeout");
        connect_state = BLE_INIT_COMPLETE;
        ble_disconnect();
        return -1;
    }

    ret = ble_register_notify(s_ble_profile.conn_id, s_ble_profile.notify_char_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register notify, error: %s", esp_err_to_name(ret));
        connect_state = BLE_INIT_COMPLETE;
        ble_disconnect();
        return -1;
    }

    /* A disconnect callback can run between the descriptor ACK and this task. */
    connect_state_t expected = BLE_SEARCHING;
    return atomic_compare_exchange_strong(&connect_state, &expected, BLE_CONNECTED) ? 0 : -1;
}

int connect_logic_ble_disconnect(void) {
    if (!s_ble_profile.connection_status.is_connected) {
        receive_camera_disconnect_handler();
        return 0;
    }
    connect_state_t old_state = connect_state;
    connect_state = BLE_DISCONNECTING;

    ESP_LOGI(TAG, "Disconnecting camera...");

    esp_err_t ret = ble_disconnect();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to disconnect camera, BLE error: %s", esp_err_to_name(ret));
        connect_state_t expected = BLE_DISCONNECTING;
        atomic_compare_exchange_strong(&connect_state, &expected, old_state);
        return -1;
    }

    return 0;
}

int connect_logic_protocol_connect(uint32_t device_id, uint8_t mac_addr_len, const int8_t *mac_addr,
                                   uint32_t fw_version, uint8_t verify_mode, uint16_t verify_data,
                                   uint8_t camera_reserved) {
    ESP_LOGI(TAG, "%s: Starting protocol connection", __FUNCTION__);
    if (mac_addr == NULL || mac_addr_len > sizeof(((connection_request_command_frame *)0)->mac_addr) ||
        connect_state != BLE_CONNECTED) return -1;
    uint16_t seq = generate_seq();

    connection_request_command_frame connection_request = {
        .device_id = device_id,
        .mac_addr_len = mac_addr_len,
        .fw_version = fw_version,
        .verify_mode = verify_mode,
        .verify_data = verify_data,
    };
    memcpy(connection_request.mac_addr, mac_addr, mac_addr_len);

    ESP_LOGI(TAG, "Sending connection request to camera...");
    CommandResult result = send_command(0x00, 0x19, CMD_WAIT_RESULT, &connection_request, seq, 1000);

    /* ACK and the camera's approval command are separate messages. A camera
     * can send approval before the ACK; consume that queued command only once. */
    if (result.error != ESP_OK && result.error != ESP_ERR_TIMEOUT) {
        connect_logic_ble_disconnect();
        return -1;
    }
    if (result.error == ESP_OK && result.reply.connection.ret_code != 0) {
        connect_logic_ble_disconnect();
        return CONNECT_PROTOCOL_REJECTED;
    }
    connection_request_command_frame approval;
    uint16_t received_seq;
    if (data_wait_approval(30000, &received_seq, &approval) != ESP_OK || approval.verify_mode != 2) {
        connect_logic_ble_disconnect();
        return -1;
    }
    if (approval.verify_data != 0) {
        connect_logic_ble_disconnect();
        return CONNECT_PROTOCOL_REJECTED;
    }

    connection_request_response_frame response = {.device_id = device_id};
    response.reserved[0] = camera_reserved;
    CommandResult ack = send_command(0, 0x19, ACK_NO_RESPONSE, &response, received_seq, 0);
    connect_state_t expected = BLE_CONNECTED;
    if (ack.error != ESP_OK || !s_ble_profile.connection_status.is_connected ||
        !atomic_compare_exchange_strong(&connect_state, &expected, PROTOCOL_CONNECTED)) {
        connect_logic_ble_disconnect();
        return -1;
    }
    return 0;
}
