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
 * If you receive this source code without DJI's authorization, you may not
 * further disseminate the information, and you must immediately remove the
 * source code and notify DJI of its removal. DJI reserves the right to pursue
 * legal actions against you for any loss(es) or damage(s) caused by your
 * failure to do so.
 */

#include "data.h"
#include "dji_protocol_parser.h"
#include <stdatomic.h>
#include <string.h>
#ifndef RR_DJI_WIRE_TEST
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "ble.h"
#include "esp_log.h"
#endif

/* The R SDK has one outgoing request at a time. The camera's pairing
 * approval is a separate request and can arrive before our request's ACK. */
typedef struct {
    uint16_t seq;
    uint8_t set, id;
    size_t length;
    uint8_t bytes[sizeof(connection_request_command_frame)];
} message_t;

static QueueHandle_t s_replies, s_approval;
static atomic_uint s_expected = UINT32_MAX;
static camera_status_update_cb_t s_status, s_mode;

static uint32_t reply_key(uint16_t seq, uint8_t set, uint8_t id)
{
    return ((uint32_t)seq << 16) | ((uint32_t)set << 8) | id;
}

esp_err_t data_init(void)
{
    if (!s_replies) s_replies = xQueueCreate(1, sizeof(message_t));
    if (!s_approval) s_approval = xQueueCreate(1, sizeof(message_t));
    return s_replies && s_approval ? ESP_OK : ESP_ERR_NO_MEM;
}

void data_disconnected(void)
{
    /* No valid RX message has an empty payload. Wake either waiter immediately. */
    const message_t closed = {0};
    if (s_replies) xQueueOverwrite(s_replies, &closed);
    if (s_approval) xQueueOverwrite(s_approval, &closed);
}

void data_register_status_update_callback(camera_status_update_cb_t cb) { s_status = cb; }
void data_register_new_status_update_callback(camera_status_update_cb_t cb) { s_mode = cb; }

void receive_camera_notify_handler(const uint8_t *data, size_t length)
{
    protocol_frame_t frame;
    if (!s_replies || !s_approval || !protocol_parse_notification(data, length, &frame)) return;
    /* Status pushes never satisfy a command, even when their sequences match.
     * Copy into aligned local storage and publish synchronously, without waiting. */
    if (!frame.reply && frame.cmd_set == 0x1d) {
        if (frame.cmd_id == 2 && s_status) {
            camera_status_push_command_frame status;
            memcpy(&status, frame.payload, sizeof(status));
            s_status(&status);
        } else if (frame.cmd_id == 6 && s_mode) {
            new_camera_status_push_command_frame mode;
            memcpy(&mode, frame.payload, sizeof(mode));
            s_mode(&mode);
        }
        return;
    }
    if (frame.reply && reply_key(frame.seq, frame.cmd_set, frame.cmd_id) != atomic_load(&s_expected)) return;
    message_t message = {.seq = frame.seq, .set = frame.cmd_set, .id = frame.cmd_id, .length = frame.size};
    if (frame.size > sizeof(message.bytes)) return;
    memcpy(message.bytes, frame.payload, frame.size);
    if (xQueueSend(frame.reply ? s_replies : s_approval, &message, 0) != pdTRUE)
        ESP_LOGW("DATA", "Dropped duplicate or late camera reply");
}

esp_err_t data_wait_approval(int timeout_ms, uint16_t *seq, connection_request_command_frame *approval)
{
    if (!s_approval || !seq || !approval) return ESP_ERR_INVALID_ARG;
    message_t message;
    if (xQueueReceive(s_approval, &message, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (message.length != sizeof(*approval) || message.set != 0 || message.id != 0x19)
        return ESP_ERR_INVALID_STATE;
    *seq = message.seq;
    memcpy(approval, message.bytes, sizeof(*approval));
    return ESP_OK;
}

esp_err_t data_exchange(const uint8_t *frame, size_t length, int timeout_ms, dji_reply_t *reply)
{
    if (!frame || length < 18 || !reply) return ESP_ERR_INVALID_ARG;
    uint16_t seq = (uint16_t)(frame[8] | (frame[9] << 8));
    unsigned idle = UINT32_MAX;
    if (!s_replies || !s_approval || !atomic_compare_exchange_strong(&s_expected, &idle,
        reply_key(seq, frame[12], frame[13]))) return ESP_ERR_INVALID_STATE;
    xQueueReset(s_replies);
    if (frame[12] == 0 && frame[13] == 0x19) xQueueReset(s_approval);
    esp_err_t err = ble_write_with_response(s_ble_profile.conn_id, s_ble_profile.write_char_handle,
                                            frame, length);
    if (err == ESP_OK) {
        TickType_t start = xTaskGetTickCount(), timeout = pdMS_TO_TICKS(timeout_ms), elapsed = 0;
        message_t message;
        err = ESP_ERR_TIMEOUT;
        while (elapsed < timeout && xQueueReceive(s_replies, &message, timeout - elapsed) == pdTRUE) {
            if (!message.length || message.length > sizeof(*reply)) {
                err = ESP_ERR_INVALID_STATE;
                break;
            }
            if (message.seq == seq && message.set == frame[12] && message.id == frame[13]) {
                memcpy(reply, message.bytes, message.length);
                err = ESP_OK;
                break;
            }
            elapsed = xTaskGetTickCount() - start;
        }
    }
    atomic_store(&s_expected, UINT32_MAX);
    return err;
}
