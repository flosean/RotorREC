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

#pragma once
#include "dji_protocol_data_structures.h"
#include <stddef.h>
#include <stdint.h>
#ifndef RR_DJI_WIRE_TEST
#include "esp_err.h"
#endif

esp_err_t data_init(void);
void data_disconnected(void);
esp_err_t data_exchange(const uint8_t *frame, size_t length, int timeout_ms, dji_reply_t *reply);
esp_err_t data_wait_approval(int timeout_ms, uint16_t *seq, connection_request_command_frame *approval);

typedef void (*camera_status_update_cb_t)(void *data);
void data_register_status_update_callback(camera_status_update_cb_t callback);
void data_register_new_status_update_callback(camera_status_update_cb_t callback);
void receive_camera_notify_handler(const uint8_t *raw_data, size_t raw_data_length);
