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

/* A validated view into a notification. The payload belongs to the caller. */
typedef struct {
    uint16_t seq;
    uint8_t cmd_set, cmd_id;
    bool reply;
    const uint8_t *payload;
    size_t size;
} protocol_frame_t;

#define DJI_TX_MAX (18 + sizeof(connection_request_command_frame))

bool protocol_parse_notification(const uint8_t *data, size_t length, protocol_frame_t *out);
size_t protocol_create_frame(uint8_t set, uint8_t id, uint8_t type, const void *payload,
                             uint16_t seq, uint8_t out[DJI_TX_MAX]);
