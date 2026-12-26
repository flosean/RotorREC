#include "gopro_protocol.h"

#include <string.h>
#include <stdio.h>

/* RequestPairingFinish: BLE payload length, command, SUCCESS, phoneName. */
const uint8_t gopro_pairing_finish[] = {
    13, 0x03, 0x01, 0x08, 0x00, 0x12, 7, 'Q','u','a','d','R','E','C'
};

const gopro_requests_t gopro_legacy = {
    .all_status = {1, GOPRO_QUERY_STATUS},
    .basic_status = {9, GOPRO_QUERY_STATUS, GOPRO_STATUS_BUSY, GOPRO_STATUS_ENCODING,
        GOPRO_STATUS_BATTERY, GOPRO_STATUS_READY, GOPRO_STATUS_PRESET_GROUP, GOPRO_STATUS_BATTERY_PRESENT,
        GOPRO_STATUS_STORAGE, GOPRO_STATUS_FREE_SPACE},
    .format = {3, GOPRO_QUERY_SETTINGS, 2, 3},
    .keepalive = {3, GOPRO_SETTING_KEEPALIVE, 1, 0x42},
};

const gopro_requests_t gopro_extended = {
    .all_status = {1, GOPRO_QUERY_STATUS_2B},
    .basic_status = {19, GOPRO_QUERY_STATUS_2B, 0, GOPRO_STATUS_BUSY, 0, GOPRO_STATUS_ENCODING,
        0, GOPRO_STATUS_BATTERY, 0, GOPRO_STATUS_READY, 0, GOPRO_STATUS_PRESET_GROUP,
        0, GOPRO_STATUS_BATTERY_PRESENT, 0, GOPRO_STATUS_FLATMODE,
        0, GOPRO_STATUS_STORAGE, 0, GOPRO_STATUS_FREE_SPACE},
    .format = {5, GOPRO_QUERY_SETTINGS_2B, 0, 2, 0, 3},
    .keepalive = {5, GOPRO_EXTENDED_SETTING, 0, GOPRO_SETTING_KEEPALIVE, 1, 0x42},
};

static uint64_t big_endian(const uint8_t *data, size_t length)
{
    uint64_t value = 0;
    for (size_t i = 0; i < length; ++i) value = (value << 8) | data[i];
    return value;
}

bool gopro_api_version_supported(const uint8_t *data, size_t length)
{
    /* 0x51 response: result, major-length/value, minor-length/value.
     * Match the official SDK's supported API 2.0, not arbitrary future 2.x. */
    return data && length == 6 && data[0] == GOPRO_CMD_API_VERSION && data[1] == 0 &&
        data[2] == 1 && data[3] == 2 && data[4] == 1 && data[5] == 0;
}

bool gopro_legacy_model(const uint8_t *hardware, size_t length)
{
    /* Avoid an unsupported protobuf query on documented legacy models. The
     * first hardware-info field is a length-prefixed big-endian model number.
     * LIT HERO (70) sits between the two Mission models. Probe all unknowns. */
    if (!hardware || length < 4 || hardware[0] != GOPRO_CMD_HARDWARE_INFO || hardware[1] ||
        !hardware[2] || hardware[2] > 4 || hardware[2] > length - 3) return false;
    switch (big_endian(hardware + 3, hardware[2])) {
    case 55: case 57: case 58: case 60: case 62: case 64: case 65: case 70: return true;
    default: return false;
    }
}

bool gopro_reply_matches(uint8_t expected, const uint8_t *data, size_t length)
{
    if (!data || length < 2) return false;
    if ((expected == GOPRO_EXTENDED_SETTING || expected == GOPRO_SETTING_KEEPALIVE) &&
        data[0] == GOPRO_SETTING_KEEPALIVE) return length == 2 && data[1] <= 2;
    if (data[0] != expected) return false;
    /* Older parsers can reject just the feature or marker as an unknown TLV. */
    if (length == 2 && (data[1] == 1 || data[1] == 2)) return true;
    if (expected == GOPRO_FEATURE_CAPABILITIES)
        return data[1] == GOPRO_CAPABILITIES_REPLY;
    if (expected == GOPRO_EXTENDED_SETTING)
        return length == 4 && data[1] == 0 && data[2] == GOPRO_SETTING_KEEPALIVE && data[3] <= 2;
    return true;
}

bool gopro_keepalive_ok(const uint8_t *data, size_t length)
{
    return gopro_reply_matches(GOPRO_EXTENDED_SETTING, data, length) && data[length - 1] == 0;
}

/* ResponseGetCameraCapabilities is proto2. Walk bounded fields so future
 * extensions, including strings containing tag bytes, cannot select a mode. */
static bool varint(const uint8_t **p, const uint8_t *end, uint64_t *value)
{
    *value = 0;
    for (unsigned shift = 0; shift < 64 && *p < end; shift += 7) {
        uint8_t b = *(*p)++;
        if (shift == 63 && b > 1) return false;
        *value |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

typedef struct {
    uint32_t number, wire;
    uint64_t value; /* Varint or byte count. */
    const uint8_t *bytes;
} proto_field_t;

static bool next_field(const uint8_t **p, const uint8_t *end, proto_field_t *field)
{
    uint64_t key;
    if (!varint(p, end, &key) || key < 8 || key > UINT32_MAX) return false;
    field->number = (uint32_t)(key >> 3);
    field->wire = (uint32_t)(key & 7);
    switch (field->wire) {
    case 0: return varint(p, end, &field->value);
    case 1: field->value = 8; break;
    case 2: if (!varint(p, end, &field->value)) return false; break;
    case 5: field->value = 4; break;
    default: return false;
    }
    if (field->value > (uint64_t)(end - *p)) return false;
    field->bytes = *p;
    *p += (size_t)field->value;
    return true;
}

bool gopro_parse_capabilities(const uint8_t *data, size_t length, bool *two_byte_ids)
{
    if (!two_byte_ids || !gopro_reply_matches(GOPRO_FEATURE_CAPABILITIES, data, length)) return false;
    if (data[1] != GOPRO_CAPABILITIES_REPLY) {
        *two_byte_ids = false; /* TLV error from a camera without this operation. */
        return true;
    }
    const uint8_t *p = data + 2, *end = data + length;
    bool schema = false, protocol = false, flag = false, wide = false;
    unsigned result = 0;
    while (p < end) {
        proto_field_t f;
        if (!next_field(&p, end, &f)) return false;
        if (f.number == 1) {
            if (result || f.wire != 0 || (f.value != 1 && f.value != 3)) return false;
            result = (unsigned)f.value;
        } else if (f.number == 2) {
            if (schema || f.wire != 2 || !f.value) return false;
            schema = true;
        } else if (f.number == 3) {
            if (protocol || f.wire != 2) return false;
            protocol = true;
            const uint8_t *sub = f.bytes;
            while (sub < p) {
                proto_field_t cap;
                if (!next_field(&sub, p, &cap)) return false;
                if (cap.number != 1) continue;
                if (flag || cap.wire != 0 || cap.value > 1) return false;
                flag = true;
                wide = cap.value == 1;
            }
        }
    }
    if (!result || (result == 1 && !schema)) return false;
    *two_byte_ids = result == 1 && wide; /* NOT_SUPPORTED or absent flag defaults to legacy. */
    return true;
}

int gopro_rx_feed(gopro_rx_t *rx, const uint8_t *packet, size_t length)
{
    if (!packet || !length) goto invalid;
    size_t header = 1;
    uint8_t first = packet[0];
    if (first & 0x80) {
        if ((first & 0x70) || !rx->expected || rx->used >= rx->expected ||
            (first & 0x0f) != rx->sequence) goto invalid;
        rx->sequence = (rx->sequence + 1) & 0x0f;
    } else {
        rx->used = 0;
        rx->sequence = 0;
        switch (first & 0x60) {
        case 0x00: rx->expected = first & 0x1f; break;
        case 0x20:
            if (length < 2) goto invalid;
            header = 2;
            rx->expected = ((size_t)(first & 0x1f) << 8) | packet[1];
            break;
        case 0x40:
            if (length < 3 || (first & 0x1f)) goto invalid;
            header = 3;
            rx->expected = ((size_t)packet[1] << 8) | packet[2];
            break;
        default: goto invalid;
        }
        if (!rx->expected || rx->expected > sizeof(rx->data)) goto invalid;
    }
    if (length <= header || length - header > rx->expected - rx->used) goto invalid;
    memcpy(rx->data + rx->used, packet + header, length - header);
    rx->used += length - header;
    return rx->used == rx->expected ? 1 : 0;
invalid:
    rx->expected = rx->used = 0;
    return -1;
}

/* Only the ID grows. Length and individual value encodings stay unchanged. */
static bool read_tlv(const uint8_t *data, size_t length, size_t *i, bool wide,
                     uint16_t *id, size_t *size)
{
    size_t width = wide ? 2 : 1;
    if (length - *i < width + 1) return false;
    *id = (uint16_t)big_endian(data + *i, width);
    *i += width;
    *size = data[(*i)++];
    return *size <= length - *i;
}

bool gopro_parse_status(const uint8_t *data, size_t length, gopro_status_t *status)
{
    if (!data || !status || length < 2 || data[1]) return false;
    bool wide = data[0] == GOPRO_QUERY_STATUS_2B;
    if (!wide && data[0] != GOPRO_QUERY_STATUS) return false;
    gopro_status_t result = {0};
    unsigned found = 0;
    int flatmode = -1;
    bool battery_absent = false;
    uint8_t seen[32] = {0};
    for (size_t i = 2; i < length;) {
        uint16_t id;
        size_t size;
        if (!read_tlv(data, length, &i, wide, &id, &size)) return false;
        /* All consumed statuses are below 256. Never alias 0x010a to encoding. */
        if (id > UINT8_MAX) { i += size; continue; }
        if (seen[id / 8] & (1U << (id % 8))) return false;
        seen[id / 8] |= (uint8_t)(1U << (id % 8));
        unsigned bit = 0;
        switch (id) {
        case GOPRO_STATUS_BUSY: case GOPRO_STATUS_ENCODING: case GOPRO_STATUS_READY:
            if (size != 1 || data[i] > 1) return false;
            if (id == GOPRO_STATUS_BUSY) { result.busy = data[i]; bit = 1; }
            if (id == GOPRO_STATUS_ENCODING) { result.encoding = data[i]; bit = 2; }
            if (id == GOPRO_STATUS_READY) { result.ready = data[i]; bit = 4; }
            break;
        case GOPRO_STATUS_BATTERY_PRESENT:
            if (size != 1 || data[i] > 1) return false;
            battery_absent = data[i] == 0;
            break;
        case GOPRO_STATUS_BATTERY:
            if (size != 1) return false;
            result.battery = data[i]; bit = 8;
            break;
        case GOPRO_STATUS_PRESET:
            if (size != 4) return false;
            result.telemetry.preset = (uint32_t)big_endian(data + i, size);
            result.telemetry.preset_valid = result.telemetry.preset != UINT32_MAX;
            break;
        case GOPRO_STATUS_HILIGHTS:
            if (size != 1) return false;
            result.telemetry.hilights = data[i];
            result.telemetry.hilights_valid = true;
            break;
        case GOPRO_STATUS_FLATMODE:
            if (size != 1) return false;
            flatmode = data[i];
            break;
        case GOPRO_STATUS_PRESET_GROUP:
            if (size != 4) return false;
            result.preset_group = (uint32_t)big_endian(data + i, size);
            bit = 16;
            break;
        /* Optional values from the official Open GoPro API 2.0 status schema.
         * Missing fields stay invalid; unknown enums are never treated as OK. */
        case 13: case 35:
            if (size != 4) return false;
            if (id == 13) {
                result.telemetry.record_time = (uint32_t)big_endian(data + i, 4);
                result.telemetry.record_time_valid = true;
            } else {
                result.telemetry.remain_time = (uint32_t)big_endian(data + i, 4);
                result.telemetry.remain_time_valid = result.telemetry.remain_time != UINT32_MAX;
            }
            break;
        case GOPRO_STATUS_FREE_SPACE: {
            if (size != 8) return false;
            /* Reserve zero for an actual zero reading, not a rounded KiB value. */
            uint64_t kb = big_endian(data + i, 8);
            uint64_t mb = kb && kb < 1024 ? 1 : kb / 1024;
            result.telemetry.remain_capacity_valid = mb <= UINT32_MAX;
            result.telemetry.remain_capacity = (uint32_t)mb;
            break;
        }
        case GOPRO_STATUS_STORAGE:
            if (size != 1) return false;
            result.telemetry.storage = data[i];
            result.telemetry.storage_valid = data[i] <= 4 || data[i] == 8;
            break;
        case 6: case 85: case 111:
            if (size != 1 || data[i] > 1) return false;
            if (id == 6) {
                result.telemetry.temperature_valid = true;
                result.telemetry.temperature = data[i] ? 2 : 0;
            } else if (id == 85) {
                result.telemetry.cold_valid = true; result.telemetry.cold = data[i];
            } else {
                result.telemetry.write_speed_valid = true; result.telemetry.write_speed_error = data[i];
            }
            break;
        default: break;
        }
        found |= bit;
        i += size;
    }
    /* Externally powered cameras may explicitly report no internal battery. */
    if (battery_absent) { found |= 8; result.battery = 0; }
    if (found != 31 || result.battery > 100) return false;
    result.battery_valid = !battery_absent;
    result.telemetry.valid = true;
    result.telemetry.recording = result.encoding;
    result.telemetry.battery = result.battery;
    result.telemetry.mode_valid = true;
    result.telemetry.video_mode = result.preset_group == GOPRO_PRESET_GROUP_VIDEO;
    /* Mission has a single flat preset group. GENERAL alone never authorizes
     * the shutter. Check EnumFlatMode for Video, Looping or Slo-Mo. */
    bool general = wide && result.preset_group == GOPRO_PRESET_GROUP_GENERAL;
    if (general || (wide && result.telemetry.video_mode && flatmode >= 0))
        result.telemetry.video_mode = flatmode == 12 || flatmode == 15 || flatmode == 27;
    result.telemetry.recording_valid = result.telemetry.video_mode;
    result.telemetry.hilights_valid &= result.telemetry.video_mode && result.encoding;
    result.telemetry.record_time_valid &= result.telemetry.video_mode;
    result.telemetry.remain_time_valid &= result.telemetry.video_mode;
    bool photo = result.preset_group == 1001 || (general && flatmode >= 16 && flatmode <= 19);
    bool lapse = result.preset_group == 1002 || (general && (flatmode == 13 || flatmode == 24));
    snprintf(result.telemetry.mode, sizeof(result.telemetry.mode), "%s",
        result.telemetry.video_mode ? "VIDEO" : photo ? "PHOTO" : lapse ? "TIMELAPSE" : "NON-VIDEO");
    *status = result;
    return true;
}

static const char *resolution(uint8_t value)
{
    switch (value) {
    case 1: return "4K"; case 4: return "2.7K"; case 6: case 111: return "2.7K4:3";
    case 7: return "1440"; case 9: return "1080"; case 12: return "720";
    case 18: case 112: return "4K4:3"; case 21: return "5.6K";
    case 24: return "5K"; case 25: return "5K4:3";
    case 26: case 107: return "5.3K8:7"; case 27: case 113: return "5.3K4:3";
    case 28: case 108: return "4K8:7"; case 31: return "8K";
    case 35: return "5.3K21:9"; case 36: return "4K21:9";
    case 37: return "4K1:1"; case 38: return "900"; case 39: return "4KSPH";
    case 40: return "8K4:3"; case 44: return "1440 4:3";
    case 100: return "5.3K"; case 109: return "4K9:16"; case 110: return "10809:16";
    default: return NULL;
    }
}

bool gopro_parse_format(const uint8_t *data, size_t length, char parameters[21])
{
    if (!data || !parameters || length < 2 || data[1]) return false;
    bool wide = data[0] == GOPRO_QUERY_SETTINGS_2B;
    if (!wide && data[0] != GOPRO_QUERY_SETTINGS) return false;
    const char *res = NULL;
    unsigned fps = 0, found = 0;
    for (size_t i = 2; i < length;) {
        uint16_t id;
        size_t size;
        if (!read_tlv(data, length, &i, wide, &id, &size)) return false;
        if (id == 2 || id == 3) {
            unsigned bit = id == 2 ? 1 : 2;
            if (size != 1 || (found & bit)) return false;
            found |= bit;
            if (id == 2) res = resolution(data[i]);
            else switch (data[i]) {
            case 0: fps = 240; break; case 1: fps = 120; break; case 2: fps = 100; break;
            case 3: fps = 90; break; case 5: fps = 60; break; case 6: fps = 50; break;
            case 8: fps = 30; break; case 9: fps = 25; break; case 10: fps = 24; break;
            case 13: fps = 200; break; case 15: fps = 400; break; case 16: fps = 360; break;
            case 17: fps = 300; break; case 18: fps = 480; break; case 19: fps = 960; break;
            case 20: fps = 800; break; default: break;
            }
        }
        i += size;
    }
    if (found != 3 || !res || !fps) return false;
    snprintf(parameters, 21, "%s %u", res, fps);
    return true;
}

bool gopro_advertisement(const uint8_t *data, size_t length, bool remembered, bool auto_wake)
{
    if (!data) return false;
    bool service = false, known = false;
    for (size_t i = 0; i < length;) {
        size_t size = data[i++];
        if (!size) break;
        if (size > length - i) return false;
        if (data[i] == 0x02 || data[i] == 0x03) {
            if ((size - 1) % 2) return false;
            for (size_t j = 1; j + 1 < size; j += 2)
                if (data[i+j] == 0xa6 && data[i+j+1] == 0xfe) service = true;
        } else if (data[i] == 0xff && size >= 3 && data[i+1] == 0xf2 && data[i+2] == 0x02) {
            /* Open GoPro advertising schemas 2 and 3 share these status bits. */
            if (size < 4 || known) return false;
            if (data[i+3] == 2 || data[i+3] == 3) {
                if (size != 15) return false;
                known = true;
                bool awake = (data[i+4] & 1) != 0;
                bool pairing = (data[i+4] & 4) != 0;
                if ((!remembered && !pairing) || (!awake && !auto_wake)) return false;
            }
        }
        i += size;
    }
    /* A service-only advertisement cannot prove the camera is awake. */
    return service && (known || auto_wake);
}
