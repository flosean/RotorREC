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

#include "command_logic.h"
#include "connect_logic.h"
#include "data.h"
#include "dji_protocol_parser.h"
#include <stdatomic.h>
#ifndef RR_DJI_WIRE_TEST
#include "ble.h"
#include "esp_log.h"
#endif

uint16_t generate_seq(void)
{
    static atomic_uint sequence;
    return (uint16_t)(atomic_fetch_add(&sequence, 1) + 1);
}

static esp_err_t send_only(uint8_t set, uint8_t id, uint8_t type, const void *payload, uint16_t seq)
{
    uint8_t frame[DJI_TX_MAX];
    size_t length = protocol_create_frame(set, id, type, payload, seq, frame);
    if (!length) return ESP_ERR_INVALID_ARG;
    return ble_write_without_response(s_ble_profile.conn_id, s_ble_profile.write_char_handle, frame, length);
}

CommandResult send_command(uint8_t set, uint8_t id, uint8_t type, const void *payload,
                           uint16_t seq, int timeout_ms)
{
    CommandResult result = {.error = ESP_ERR_INVALID_STATE};
    connect_state_t state = connect_logic_get_state();
    if (state != BLE_CONNECTED && state != PROTOCOL_CONNECTED) return result;
    if (type == ACK_NO_RESPONSE || type == CMD_NO_RESPONSE) {
        result.error = send_only(set, id, type, payload, seq);
        return result;
    }
    if (type != CMD_WAIT_RESULT && type != CMD_RESPONSE_OR_NOT) return result;
    uint8_t frame[DJI_TX_MAX];
    size_t length = protocol_create_frame(set, id, type, payload, seq, frame);
    result.error = data_exchange(frame, length, timeout_ms, &result.reply);
    if (result.error != ESP_OK) ESP_LOGW("DJI", "No reply to %02x/%02x, error %d", set, id, result.error);
    return result;
}

bool command_logic_check_version(void)
{
    if (connect_logic_get_state() != PROTOCOL_CONNECTED) return false;
    CommandResult result = send_command(0, 0, CMD_WAIT_RESULT, NULL, generate_seq(), 5000);
    return result.error == ESP_OK && result.reply.version.ack_result == 0;
}

int command_logic_set_recording(bool recording)
{
    if (connect_logic_get_state() != PROTOCOL_CONNECTED) return -2;
    record_control_command_frame_t command = {.device_id = 0x33ff0000, .record_ctrl = recording ? 0 : 1};
    CommandResult result = send_command(0x1d, 3, CMD_RESPONSE_OR_NOT, &command, generate_seq(), 5000);
    return result.error == ESP_OK ? result.reply.record.ret_code : -2;
}

int subscript_camera_status(uint8_t push_mode, uint8_t push_freq)
{
    if (connect_logic_get_state() != PROTOCOL_CONNECTED) return -1;
    camera_status_subscription_command_frame command = {.push_mode = push_mode, .push_freq = push_freq};
    return send_only(0x1d, 5, CMD_NO_RESPONSE, &command, generate_seq()) == ESP_OK ? 0 : -1;
}
