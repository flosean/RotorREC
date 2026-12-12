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

#include "dji_protocol_parser.h"
#include "custom_crc16.h"
#include "custom_crc32.h"
#include <string.h>

/* Frame: 12-byte header, command set and ID, payload, then CRC32.
 * A connection request and its ACK share an ID but have different layouts. */
enum { HEADER = 12, PAYLOAD = HEADER + 2, OVERHEAD = PAYLOAD + 4 };

static uint16_t read16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void write16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

/* Only consume the known prefix. Firmware can append fields, including
 * variable-length SDK version text after the product ID. */
static size_t incoming_size(uint8_t set, uint8_t id, bool reply)
{
    if (set == 0 && id == 0x19)
        return reply ? sizeof(connection_request_response_frame) : sizeof(connection_request_command_frame);
    if (reply && set == 0 && id == 0) return sizeof(version_query_response_frame_t);
    if (set == 0x1d) {
        if (reply && id == 3) return sizeof(record_control_response_frame_t);
        if (!reply && id == 2) return sizeof(camera_status_push_command_frame);
        if (!reply && id == 6) return sizeof(new_camera_status_push_command_frame);
    }
    return 0;
}

bool protocol_parse_notification(const uint8_t *data, size_t length, protocol_frame_t *out)
{
    if (!data || !out || length < OVERHEAD || data[0] != 0xaa ||
        (read16(data + 1) & 0x3ff) != length ||
        calculate_crc16(data, 10) != read16(data + 10)) return false;
    const uint8_t *tail = data + length - 4;
    uint32_t crc = read16(tail) | ((uint32_t)read16(tail + 2) << 16);
    if (crc != calculate_crc32(data, length - 4)) return false;

    bool reply = (data[3] & 0x20) != 0;
    size_t size = incoming_size(data[12], data[13], reply);
    if (!size || size > length - OVERHEAD) return false;
    *out = (protocol_frame_t){.seq = read16(data + 8), .cmd_set = data[12], .cmd_id = data[13],
        .reply = reply, .payload = data + PAYLOAD, .size = size};
    return true;
}

size_t protocol_create_frame(uint8_t set, uint8_t id, uint8_t type, const void *payload,
                             uint16_t seq, uint8_t out[DJI_TX_MAX])
{
    bool reply = (type & 0x20) != 0;
    size_t size;
    if (set == 0 && id == 0x19)
        size = reply ? sizeof(connection_request_response_frame) : sizeof(connection_request_command_frame);
    else if (!reply && set == 0 && id == 0) size = 0;
    else if (!reply && set == 0x1d && id == 3) size = sizeof(record_control_command_frame_t);
    else if (!reply && set == 0x1d && id == 5) size = sizeof(camera_status_subscription_command_frame);
    else return 0;
    if (!out || (size && !payload) || OVERHEAD + size > DJI_TX_MAX) return 0;

    memset(out, 0, HEADER);
    out[0] = 0xaa;
    write16(out + 1, (uint16_t)(OVERHEAD + size));
    out[3] = type;
    write16(out + 8, seq);
    write16(out + 10, calculate_crc16(out, 10));
    out[12] = set;
    out[13] = id;
    if (size) memcpy(out + PAYLOAD, payload, size);
    uint32_t crc = calculate_crc32(out, PAYLOAD + size);
    write16(out + PAYLOAD + size, (uint16_t)crc);
    write16(out + PAYLOAD + size + 2, (uint16_t)(crc >> 16));
    return OVERHEAD + size;
}
