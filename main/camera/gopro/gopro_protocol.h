#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../camera_types.h"

/* Official EnumPresetGroup, not the similarly named icon IDs (0/1/2). */
#define GOPRO_PRESET_GROUP_VIDEO 1000U
#define GOPRO_PRESET_GROUP_GENERAL 2000U

/* Open GoPro BLE IDs; lengths on the wire do not include the packet header. */
enum {
    GOPRO_CMD_SHUTTER = 0x01,
    GOPRO_CMD_HILIGHT = 0x18,
    GOPRO_CMD_HARDWARE_INFO = 0x3c,
    GOPRO_CMD_IDENTIFY = 0x50,
    GOPRO_CMD_API_VERSION = 0x51,
    GOPRO_QUERY_STATUS = 0x13,
    GOPRO_QUERY_SETTINGS = 0x12,
    GOPRO_QUERY_SETTINGS_2B = 0x15,
    GOPRO_QUERY_STATUS_2B = 0x16,
    GOPRO_FEATURE_CAPABILITIES = 0xf5,
    GOPRO_GET_CAPABILITIES = 0x6c,
    GOPRO_CAPABILITIES_REPLY = 0xec,
    GOPRO_EXTENDED_SETTING = 0xff,
    GOPRO_SETTING_KEEPALIVE = 0x5b,
    GOPRO_STATUS_BATTERY_PRESENT = 1,
    GOPRO_STATUS_BUSY = 8,
    GOPRO_STATUS_HILIGHTS = 58,
    GOPRO_STATUS_PRESET = 97,
    GOPRO_STATUS_ENCODING = 10,
    GOPRO_STATUS_STORAGE = 33,
    GOPRO_STATUS_FREE_SPACE = 54,
    GOPRO_STATUS_BATTERY = 70,
    GOPRO_STATUS_READY = 82,
    GOPRO_STATUS_FLATMODE = 89,
    GOPRO_STATUS_PRESET_GROUP = 96,
};
bool gopro_api_version_supported(const uint8_t *data, size_t length);
/* A complete negative hardware-info reply permits one early read, then
 * the original 500 ms retry points through 4.5 s. Zero ends the probe. */
static inline unsigned gopro_hardware_retry_ms(unsigned attempt)
{
    if (attempt == 0) return 100;
    if (attempt == 1) return 400;
    return attempt < 10 ? 500 : 0;
}

bool gopro_legacy_model(const uint8_t *hardware, size_t length);
bool gopro_parse_capabilities(const uint8_t *data, size_t length, bool *two_byte_ids);

/* Small, single-packet writes. Byte zero is the payload size. */
typedef struct {
    uint8_t all_status[2], basic_status[20], format[6], keepalive[6];
} gopro_requests_t;
extern const gopro_requests_t gopro_legacy, gopro_extended;
extern const uint8_t gopro_pairing_finish[14];
bool gopro_reply_matches(uint8_t expected, const uint8_t *data, size_t length);
bool gopro_keepalive_ok(const uint8_t *data, size_t length);

/* Open GoPro BLE packetization. Each response characteristic needs its own RX. */
typedef struct {
    uint8_t data[2048];
    size_t expected;
    size_t used;
    uint8_t sequence;
} gopro_rx_t;

/* -1: malformed, 0: incomplete, 1: complete (data/used valid until next call). */
int gopro_rx_feed(gopro_rx_t *rx, const uint8_t *packet, size_t length);

typedef struct {
    bool encoding;
    bool busy;
    bool ready;
    bool battery_valid;
    uint8_t battery;
    uint32_t preset_group;
    camera_snapshot_t telemetry;
} gopro_status_t;

/* Accept a complete successful 0x13 or 0x16 with every required status present. */
bool gopro_parse_status(const uint8_t *data, size_t length, gopro_status_t *status);
bool gopro_parse_format(const uint8_t *data, size_t length, char parameters[21]);
bool gopro_advertisement(const uint8_t *data, size_t length, bool remembered, bool auto_wake);
