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
#include "enums_logic.h"
#include "dji_protocol_data_structures.h"

typedef struct {
    int error;
    dji_reply_t reply;
} CommandResult;

uint16_t generate_seq(void);
CommandResult send_command(uint8_t set, uint8_t id, uint8_t type, const void *payload,
                           uint16_t seq, int timeout_ms);
bool command_logic_check_version(void);
int command_logic_set_recording(bool recording);
int subscript_camera_status(uint8_t push_mode, uint8_t push_freq);
