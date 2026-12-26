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

#ifndef __BLE_H__
#define __BLE_H__

#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stddef.h>
#include "esp_err.h"
#include "esp_gatt_defs.h"
#include "esp_gattc_api.h"

typedef struct {
    atomic_bool is_connected; // Connection status
} connection_status_t;

typedef struct {
    atomic_bool notify_char_handle_found; // Notify characteristic handle found
    atomic_bool write_char_handle_found;  // Write characteristic handle found
} handle_discovery_t;

typedef struct {
    uint16_t conn_id;              // Connection ID
    esp_gatt_if_t gattc_if;        // GATT client interface

    uint16_t notify_char_handle;   // Notify characteristic handle
    uint16_t write_char_handle;    // Write characteristic handle
    uint16_t read_char_handle;     // Read characteristic handle

    uint16_t service_start_handle; // Service start handle
    uint16_t service_end_handle;   // Service end handle

    esp_bd_addr_t remote_bda;      // Remote Bluetooth device address

    connection_status_t connection_status;     // Connection status
    handle_discovery_t handle_discovery;       // Handle discovery status
} ble_profile_t;

extern ble_profile_t s_ble_profile;

typedef void (*ble_notify_callback_t)(const uint8_t *data, size_t length);

typedef void (*connect_logic_state_callback_t)(void);

typedef struct {
    int8_t rssi;
    uint8_t address_type;
    uint16_t mtu;
    bool target_service_found;
} ble_diagnostics_t;

// Select once before ble_init(). Default is the Action 2 / R SDK transport.
void ble_select_nano(bool enabled);
esp_err_t ble_init(void);

esp_err_t ble_start_scanning_and_connect(bool reconnect);

void ble_set_reconnect_target(const uint8_t address[ESP_BD_ADDR_LEN], uint8_t address_type);

bool ble_connect_attempt_finished(void);
bool ble_client_registered(void);
bool ble_reconnect_target_absent(void);

esp_err_t ble_cancel_pending_connect(void);

esp_err_t ble_disconnect(void);

esp_err_t ble_read(uint16_t conn_id, uint16_t handle);

esp_err_t ble_write_without_response(uint16_t conn_id, uint16_t handle, const uint8_t *data, size_t length);

esp_err_t ble_write_with_response(uint16_t conn_id, uint16_t handle, const uint8_t *data, size_t length);

esp_err_t ble_register_notify(uint16_t conn_id, uint16_t char_handle);

void ble_set_notify_callback(ble_notify_callback_t cb);

void ble_set_state_callback(connect_logic_state_callback_t cb);

void ble_get_diagnostics(ble_diagnostics_t *diagnostics);

#endif
