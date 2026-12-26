#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "camera/gopro/gopro_protocol.h"
#include "betaflight/bf_control.h"

static void packet_tests(void)
{
    assert(gopro_pairing_finish[0] == sizeof(gopro_pairing_finish) - 1);
    assert(!memcmp(gopro_pairing_finish + 1, "\x03\x01\x08\x00\x12", 5));
    assert(gopro_pairing_finish[6] == sizeof("QuadREC") - 1);
    assert(!memcmp(gopro_pairing_finish + 7, "QuadREC", sizeof("QuadREC") - 1));

    uint8_t version[] = {0x51, 0, 1, 2, 1, 0};
    assert(gopro_api_version_supported(version, sizeof(version)));
    for (size_t i = 0; i < sizeof(version); ++i)
        assert(!gopro_api_version_supported(version, i));
    version[5] = 1;
    assert(!gopro_api_version_supported(version, sizeof(version)));
    version[5] = 0; version[1] = 1;
    assert(!gopro_api_version_supported(version, sizeof(version)));
    gopro_rx_t rx = {0};
    const uint8_t ack[] = {2, 1, 0};
    assert(gopro_rx_feed(&rx, ack, sizeof(ack)) == 1);
    assert(rx.used == 2 && rx.data[0] == 1 && rx.data[1] == 0);
    const uint8_t first[] = {0x20, 6, 0x13, 0, 8};
    const uint8_t last[] = {0x80, 1, 0, 10};
    assert(gopro_rx_feed(&rx, first, sizeof(first)) == 0);
    assert(gopro_rx_feed(&rx, last, sizeof(last)) == 1);
    assert(rx.used == 6 && rx.data[5] == 10);
    assert(gopro_rx_feed(&rx, last, sizeof(last)) == -1); /* orphan */
    assert(gopro_rx_feed(&rx, first, sizeof(first)) == 0);
    const uint8_t out_of_order[] = {0x81, 1};
    assert(gopro_rx_feed(&rx, out_of_order, sizeof(out_of_order)) == -1);
    const uint8_t oversized[] = {0x28, 1, 0}; /* 2049 > capacity */
    assert(gopro_rx_feed(&rx, oversized, sizeof(oversized)) == -1);
    const uint8_t extended16[] = {0x40, 0, 2, 1, 0};
    assert(gopro_rx_feed(&rx, extended16, sizeof(extended16)) == 1);
    const uint8_t overflow[] = {1, 1, 0};
    assert(gopro_rx_feed(&rx, overflow, sizeof(overflow)) == -1);
    assert(gopro_rx_feed(&rx, NULL, 0) == -1);
    const uint8_t short_header[] = {0x20};
    assert(gopro_rx_feed(&rx, short_header, sizeof(short_header)) == -1);
    const uint8_t reserved[] = {0x60, 1, 0};
    assert(gopro_rx_feed(&rx, reserved, sizeof(reserved)) == -1);
    /* A new start packet replaces an unfinished reply. */
    assert(gopro_rx_feed(&rx, first, sizeof(first)) == 0);
    assert(gopro_rx_feed(&rx, ack, sizeof(ack)) == 1);
    const uint8_t wrap_start[] = {0x20, 19, 42};
    assert(gopro_rx_feed(&rx, wrap_start, sizeof(wrap_start)) == 0);
    for (unsigned i = 0; i < 18; ++i) {
        uint8_t part[] = {(uint8_t)(0x80 | (i & 15)), (uint8_t)i};
        assert(gopro_rx_feed(&rx, part, sizeof(part)) == (i == 17 ? 1 : 0));
    }
    assert(rx.data[18] == 17);
    gopro_rx_t other = {0};
    assert(gopro_rx_feed(&rx, first, sizeof(first)) == 0);
    assert(gopro_rx_feed(&other, ack, sizeof(ack)) == 1);
    assert(gopro_rx_feed(&rx, last, sizeof(last)) == 1);
}

static void capability_tests(void)
{
    uint8_t hw[] = {0x3c,0,4,0,0,0,70,3,'c','a','m'};
    assert(gopro_legacy_model(hw, sizeof(hw))); /* LIT HERO */
    assert(!gopro_legacy_model(hw, 6));
    hw[6] = 65;
    assert(gopro_legacy_model(hw, sizeof(hw)));
    hw[6] = 69;
    assert(!gopro_legacy_model(hw, sizeof(hw)));
    hw[6] = 71;
    assert(!gopro_legacy_model(hw, sizeof(hw)));
    hw[6] = 99;
    assert(!gopro_legacy_model(hw, sizeof(hw)));

    /* Split ResponseGetCameraCapabilities at the nested message. */
    gopro_rx_t rx = {0};
    const uint8_t first[] = {13,0xf5,0xec,0x08,1,0x12,3,'v','1','0',0x1a};
    const uint8_t last[] = {0x80,2,0x08,1};
    assert(gopro_rx_feed(&rx, first, sizeof(first)) == 0);
    assert(gopro_rx_feed(&rx, last, sizeof(last)) == 1);
    bool wide = false;
    assert(gopro_parse_capabilities(rx.data, rx.used, &wide) && wide);
    for (size_t i = 0; i < rx.used; ++i) {
        if (i == 9) continue; /* Valid response without optional protocol. */
        assert(!gopro_parse_capabilities(rx.data, i, &wide) && wide);
    }
    assert(gopro_parse_capabilities(rx.data, 9, &wide) && !wide);
    rx.data[12] = 0;
    assert(gopro_parse_capabilities(rx.data, rx.used, &wide) && !wide);
    rx.data[12] = 2;
    assert(!gopro_parse_capabilities(rx.data, rx.used, &wide));
    rx.data[12] = 1;
    rx.data[3] = 2; /* Error with a stale true bit. */
    assert(!gopro_parse_capabilities(rx.data, rx.used, &wide));
    rx.data[3] = 3; /* NOT_SUPPORTED */
    assert(gopro_parse_capabilities(rx.data, rx.used, &wide) && !wide);
    rx.data[1] = 0xed;
    assert(!gopro_reply_matches(0xf5, rx.data, rx.used));
    assert(!gopro_parse_capabilities(rx.data, rx.used, &wide));
    const uint8_t error[] = {0xf5,2};
    assert(gopro_parse_capabilities(error, sizeof(error), &wide) && !wide);
    const uint8_t reordered[] = {0xf5,0xec, 0x1a,4,0x10,0,0x08,1,
        0x12,1,'1', 0xa0,1,0x80,1, 0x08,1};
    assert(gopro_parse_capabilities(reordered, sizeof(reordered), &wide) && wide);
    const uint8_t hidden[] = {0xf5,0xec, 0x08,1,0x12,1,'1',0x22,4,0x1a,2,0x08,1};
    assert(gopro_parse_capabilities(hidden, sizeof(hidden), &wide) && !wide);
    const uint8_t duplicate[] = {0xf5,0xec,0x08,1,0x12,1,'1',0x1a,4,0x08,1,0x08,0};
    assert(!gopro_parse_capabilities(duplicate, sizeof(duplicate), &wide));
    const uint8_t overflow[] = {0xf5,0xec,0x08,1,0x12,1,'1',0x1a,
        0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,2};
    assert(!gopro_parse_capabilities(overflow, sizeof(overflow), &wide));
    const uint8_t truncated[] = {0xf5,0xec,0x08,1,0x12,1,'1',0x1a,1,8,0x08,1};
    assert(!gopro_parse_capabilities(truncated, sizeof(truncated), &wide));
}

static void request_tests(void)
{
#define PACKET(actual, ...) do { const uint8_t bytes[] = {__VA_ARGS__}; \
    assert(sizeof(bytes) <= sizeof(actual) && (actual)[0] + 1U == sizeof(bytes)); \
    assert(memcmp((actual), bytes, sizeof(bytes)) == 0); } while (0)
    PACKET(gopro_legacy.all_status, 1,0x13);
    PACKET(gopro_legacy.basic_status, 9,0x13,8,10,70,82,96,1,33,54);
    PACKET(gopro_legacy.format, 3,0x12,2,3);
    PACKET(gopro_legacy.keepalive, 3,0x5b,1,0x42);
    PACKET(gopro_extended.all_status, 1,0x16);
    PACKET(gopro_extended.basic_status, 19,0x16,0,8,0,10,0,70,0,82,0,96,0,1,0,89,0,33,0,54);
    PACKET(gopro_extended.format, 5,0x15,0,2,0,3);
    PACKET(gopro_extended.keepalive, 5,0xff,0,0x5b,1,0x42);
#undef PACKET
    uint8_t ack[] = {0xff,0,0x5b,0};
    assert(gopro_keepalive_ok(ack, sizeof(ack)));
    for (size_t i = 0; i < sizeof(ack); ++i) assert(!gopro_keepalive_ok(ack, i));
    ack[3] = 2;
    assert(gopro_reply_matches(0xff, ack, sizeof(ack)) && !gopro_keepalive_ok(ack, sizeof(ack)));
    ack[3] = 3;
    assert(!gopro_reply_matches(0xff, ack, sizeof(ack)));
    ack[3] = 0; ack[1] = 1;
    assert(!gopro_reply_matches(0xff, ack, sizeof(ack)) && !gopro_keepalive_ok(ack, sizeof(ack)));
    assert(gopro_keepalive_ok((uint8_t[]){0x5b,0}, 2));
    assert(!gopro_keepalive_ok((uint8_t[]){0x5b,1}, 2));
    assert(!gopro_reply_matches(0xff, (uint8_t[]){0x5b,0xff}, 2));
    assert(!gopro_reply_matches(0x16, (uint8_t[]){0x13,0}, 2));
    assert(!gopro_reply_matches(0x16, (uint8_t[]){0x96,0}, 2));
    assert(!gopro_reply_matches(0x15, (uint8_t[]){0x95,0}, 2));
}

static void telemetry_tests(void)
{
    uint8_t reply[] = {0x13, 0, 8,1,0, 10,1,1, 70,1,84, 82,1,1, 96,4,0,0,3,232,
        13,4,0,1,0,2, 35,4,0,0,1,44, 54,8,0,0,0,0,0,0,8,0,
        33,1,2, 6,1,1, 85,1,0, 111,1,1, 58,1,3, 97,4,0,1,2,3};
    gopro_status_t status;
    assert(gopro_parse_status(reply, sizeof(reply), &status));
    camera_snapshot_t s = status.telemetry;
    assert(s.record_time_valid && s.record_time == 65538 && !s.record_time_estimated);
    assert(s.remain_time_valid && s.remain_time == 300);
    assert(s.remain_capacity_valid && s.remain_capacity == 2);
    assert(s.storage_valid && s.storage == 2 && s.temperature_valid && s.temperature == 2);
    assert(s.hilights_valid && s.hilights == 3 && s.preset_valid && s.preset == 0x10203);
    assert(s.cold_valid && !s.cold && s.write_speed_valid && s.write_speed_error);
    reply[19] = 233; /* Photo mode: video durations no longer meaningful. */
    assert(gopro_parse_status(reply, sizeof(reply), &status));
    assert(status.telemetry.mode_valid && !status.telemetry.video_mode &&
           !status.telemetry.record_time_valid && !status.telemetry.remain_time_valid);
    assert(!strcmp(status.telemetry.mode, "PHOTO") && !status.telemetry.hilights_valid);
    reply[44] = 255; /* Unrecognized SD enum is unknown, never normal. */
    assert(gopro_parse_status(reply, sizeof(reply), &status) && !status.telemetry.storage_valid);
    reply[21] = 3; /* Bad known TLV length rejects without partial output. */
    assert(!gopro_parse_status(reply, sizeof(reply), &status));
    uint8_t format[] = {0x12,0,2,1,100,3,1,5};
    char parameters[21] = "unchanged";
    assert(gopro_parse_format(format, sizeof(format), parameters) && !strcmp(parameters, "5.3K 60"));
    format[4] = 255;
    assert(!gopro_parse_format(format, sizeof(format), parameters));
    assert(!strcmp(parameters, "5.3K 60"));
    for (size_t i = 0; i < sizeof(format); ++i) assert(!gopro_parse_format(format, i, parameters));
}

static void storage_tests(void)
{
    uint8_t tlv[] = {0x13,0, 8,1,0, 10,1,0, 70,1,90, 82,1,1, 96,4,0,0,3,232,
        33,1,0, 54,8,0,0,0,0,0,0,4,0, 111,1,0, 112,1,7};
    const uint8_t codes[] = {0,1,2,3,4,8,255};
    const uint16_t expected[] = {0, CAMERA_WARN_SD_FULL, CAMERA_WARN_SD_MISSING, CAMERA_WARN_SD_ERROR,
        CAMERA_WARN_SD_BUSY, CAMERA_WARN_SD_CHANGED, 0};
    gopro_status_t s;
    for (size_t i = 0; i < sizeof(codes); ++i) {
        tlv[22] = codes[i];
        assert(gopro_parse_status(tlv, sizeof(tlv), &s));
        assert(camera_storage_warnings(CAMERA_PROTOCOL_GOPRO, &s.telemetry) == expected[i]);
        assert(camera_start_blocked(CAMERA_PROTOCOL_GOPRO, &s.telemetry) == (expected[i] != 0));
    }
    tlv[22] = 0; tlv[31] = 0; tlv[32] = 1;
    assert(gopro_parse_status(tlv, sizeof(tlv), &s));
    assert(!camera_start_blocked(CAMERA_PROTOCOL_GOPRO, &s.telemetry)); /* 1 KiB is not zero. */
    tlv[32] = 0;
    assert(gopro_parse_status(tlv, sizeof(tlv), &s));
    assert(camera_storage_warnings(CAMERA_PROTOCOL_GOPRO, &s.telemetry) == CAMERA_WARN_CHECK_STORAGE);
    tlv[22] = 2;
    assert(gopro_parse_status(tlv, sizeof(tlv), &s));
    assert(camera_storage_warnings(CAMERA_PROTOCOL_GOPRO, &s.telemetry) == CAMERA_WARN_SD_MISSING);
    memset(tlv+25, 255, 8); tlv[22] = 0; tlv[35] = 1;
    assert(gopro_parse_status(tlv, sizeof(tlv), &s) && !s.telemetry.remain_capacity_valid);
    assert(camera_storage_warnings(CAMERA_PROTOCOL_GOPRO, &s.telemetry) == CAMERA_WARN_SD_SLOW);
    uint8_t wide[] = {0x16,0, 0,8,1,0, 0,10,1,0, 0,70,1,84, 0,82,1,1, 0,96,4,0,0,7,208,
        0,89,1,12, 0,33,1,0, 0,54,8,0,0,0,0,0,0,0,0};
    assert(gopro_parse_status(wide, sizeof(wide), &s) && s.telemetry.recording_valid);
    assert(camera_start_blocked(CAMERA_PROTOCOL_GOPRO, &s.telemetry));
    wide[sizeof(wide)-2] = 4;
    assert(gopro_parse_status(wide, sizeof(wide), &s) && !camera_start_blocked(CAMERA_PROTOCOL_GOPRO, &s.telemetry));
}

static void status_tests(void)
{
    /* Open GoPro 0x13 TLVs: encoding, busy, battery %, ready, preset group. */
    uint8_t reply[] = {0x13, 0, 10, 1, 1, 8, 1, 0, 70, 1, 84,
                      82, 1, 1, 96, 4, 0, 0, 0x03, 0xe8};
    gopro_status_t status = {0};
    assert(gopro_parse_status(reply, sizeof(reply), &status));
    assert(status.battery_valid && !status.telemetry.hilights_valid && !status.telemetry.preset_valid);
    assert(status.encoding && !status.busy && status.ready &&
           status.battery == 84 && status.preset_group == GOPRO_PRESET_GROUP_VIDEO);
    for (size_t i = 0; i < sizeof(reply); ++i)
        assert(!gopro_parse_status(reply, i, &status));
    reply[10] = 101;
    assert(!gopro_parse_status(reply, sizeof(reply), &status));
    assert(status.battery == 84); /* malformed data must not partially overwrite */
    reply[10] = 84;
    reply[4] = 2;
    assert(!gopro_parse_status(reply, sizeof(reply), &status));
    reply[4] = 0;
    reply[1] = 1;
    assert(!gopro_parse_status(reply, sizeof(reply), &status));
    reply[1] = 0;
    reply[19] = 0xe9;
    assert(gopro_parse_status(reply, sizeof(reply), &status));
    assert(status.preset_group == 1001 && !status.encoding);
    uint8_t extra[23];
    memcpy(extra, reply, sizeof(reply));
    memcpy(extra + sizeof(reply), (uint8_t[]){70, 1, 30}, 3);
    assert(!gopro_parse_status(extra, sizeof(extra), &status));
    extra[20] = 200; /* unknown TLVs can be skipped */
    assert(gopro_parse_status(extra, sizeof(extra), &status));
    extra[21] = 4;
    assert(!gopro_parse_status(extra, sizeof(extra), &status));
    uint8_t naked[] = {0x13,0, 10,1,1, 8,1,0, 82,1,1, 96,4,0,0,3,232, 1,1,0, 70,1,255};
    assert(gopro_parse_status(naked, sizeof(naked), &status) && !status.battery_valid && status.encoding);
    assert(gopro_parse_status(naked, sizeof(naked)-3, &status) && !status.battery_valid);
    naked[19] = 1;
    assert(!gopro_parse_status(naked, sizeof(naked), &status));
    assert(!gopro_parse_status(naked, sizeof(naked)-3, &status));
    const uint8_t shutter_ack[] = {1, 0};
    assert(!gopro_parse_status(shutter_ack, sizeof(shutter_ack), &status));
}

static void wide_status_tests(void)
{
    /* GENERAL preset group with Standard Video flatmode, including optional
     * telemetry and an unknown 0x010a that must never alias encoding. */
    uint8_t reply[] = {0x16,0, 0,8,1,0, 0,10,1,1, 0,70,1,84, 0,82,1,1,
        0,96,4,0,0,7,208, 0,89,1,12, 0,58,1,4, 0,97,4,0,1,2,3,
        0,13,4,0,0,0,43, 0,54,8,0,0,0,0,0,0,8,0, 1,10,1,0};
    gopro_status_t s = {0};
    assert(gopro_parse_status(reply, sizeof(reply), &s));
    assert(s.battery_valid && s.battery == 84 && s.ready && !s.busy && s.encoding);
    assert(s.preset_group == 2000 && s.telemetry.video_mode && s.telemetry.recording_valid);
    assert(s.telemetry.hilights_valid && s.telemetry.hilights == 4);
    assert(s.telemetry.preset_valid && s.telemetry.preset == 0x10203);
    assert(s.telemetry.record_time_valid && s.telemetry.record_time == 43);
    assert(s.telemetry.remain_capacity_valid && s.telemetry.remain_capacity == 2);
    for (size_t i = 0; i < 25; ++i) assert(!gopro_parse_status(reply, i, &s));
    for (size_t i = sizeof(reply)-3; i < sizeof(reply); ++i) assert(!gopro_parse_status(reply, i, &s));
    assert(s.encoding && s.telemetry.recording_valid);
    reply[sizeof(reply)-4] = 0; /* Duplicate encoding. */
    assert(!gopro_parse_status(reply, sizeof(reply), &s));
    reply[6] = 1; /* The only encoding ID in the compact response is 0x010a. */
    assert(!gopro_parse_status(reply, 29, &s));
    reply[6] = 0;
    assert(gopro_parse_status(reply, 25, &s) && !s.telemetry.recording_valid);
    reply[28] = 16;
    assert(gopro_parse_status(reply, 29, &s) && !s.telemetry.recording_valid);
    assert(!strcmp(s.telemetry.mode, "PHOTO") && !s.telemetry.hilights_valid);
    reply[28] = 13;
    assert(gopro_parse_status(reply, 29, &s) && !s.telemetry.video_mode && !strcmp(s.telemetry.mode, "TIMELAPSE"));
    reply[28] = 255;
    assert(gopro_parse_status(reply, 29, &s) && !s.telemetry.recording_valid);
    reply[28] = 27;
    assert(gopro_parse_status(reply, 29, &s) && s.telemetry.recording_valid);
    reply[28] = 15;
    assert(gopro_parse_status(reply, 29, &s) && s.telemetry.recording_valid);
    reply[23] = 3; reply[24] = 232; /* VIDEO */
    reply[28] = 16;
    assert(gopro_parse_status(reply, 29, &s) && !s.telemetry.recording_valid);
    reply[28] = 12; reply[9] = 0;
    assert(gopro_parse_status(reply, 29, &s) && s.telemetry.recording_valid && !s.encoding);
    reply[24] = 233;
    assert(gopro_parse_status(reply, 29, &s) && !s.telemetry.recording_valid);
    reply[1] = 2;
    assert(!gopro_parse_status(reply, 29, &s));
    reply[1] = 0; reply[0] = 0x96;
    assert(!gopro_parse_status(reply, 29, &s));
    const uint8_t naked[] = {0x16,0,0,8,1,0,0,10,1,1,0,82,1,1,0,96,4,0,0,3,232,0,1,1,0};
    assert(gopro_parse_status(naked, sizeof(naked), &s) && !s.battery_valid && s.encoding);
}

static void wide_format_tests(void)
{
    uint8_t format[] = {0x15,0, 1,2,1,1, 0,2,1,40, 0,3,1,5};
    char parameters[21] = "";
    assert(gopro_parse_format(format, sizeof(format), parameters) && !strcmp(parameters, "8K4:3 60"));
    format[9] = 44;
    assert(gopro_parse_format(format, sizeof(format), parameters) && !strcmp(parameters, "1440 4:3 60"));
    format[9] = 9;
    const char *expected[] = {"1080 480", "1080 960", "1080 800"};
    for (uint8_t i = 0; i < 3; ++i) {
        format[13] = (uint8_t)(18+i);
        assert(gopro_parse_format(format, sizeof(format), parameters) && !strcmp(parameters, expected[i]));
    }
    for (size_t i = 0; i < sizeof(format); ++i) assert(!gopro_parse_format(format, i, parameters));
    format[2] = 0;
    assert(!gopro_parse_format(format, sizeof(format), parameters));
    format[2] = 1; format[6] = 2;
    assert(!gopro_parse_format(format, sizeof(format), parameters) && !strcmp(parameters, "1080 800"));
    format[6] = 0; format[0] = 0x95;
    assert(!gopro_parse_format(format, sizeof(format), parameters));
}

static void advertisement_tests(void)
{
    const uint8_t adv[] = {2, 1, 6, 5, 2, 0x0a, 0x18, 0xa6, 0xfe};
    assert(gopro_advertisement(adv, sizeof(adv), false, true));
    assert(!gopro_advertisement(adv, sizeof(adv) - 1, false, true));
    const uint8_t unrelated[] = {3, 3, 0xf0, 0xff};
    assert(!gopro_advertisement(unrelated, sizeof(unrelated), false, true));
    assert(!gopro_advertisement(adv, sizeof(adv), true, false));
    uint8_t camera[23] = {2,1,6, 3,2,0xa6,0xfe, 15,0xff,0xf2,2,2,0};
    for (uint8_t schema = 2; schema <= 3; schema++) {
        camera[11] = schema; camera[12] = 0;
        assert(!gopro_advertisement(camera, sizeof(camera), false, true));
        assert(!gopro_advertisement(camera, sizeof(camera), true, false));
        assert(gopro_advertisement(camera, sizeof(camera), true, true));
        camera[12] = 1;
        assert(gopro_advertisement(camera, sizeof(camera), true, false));
        assert(!gopro_advertisement(camera, sizeof(camera), false, true));
        camera[12] = 5;
        assert(gopro_advertisement(camera, sizeof(camera), false, false));
        assert(!gopro_advertisement(camera, sizeof(camera)-1, false, true));
    }
}

static void bridge_tests(void)
{
    camera_controller_state_t camera = {
        .protocol = CAMERA_PROTOCOL_GOPRO, .phase = CAMERA_PHASE_READY,
        .recording_valid = true, .battery_valid = true, .snapshot.battery = 84,
    };
    char lines[2][17];
    bf_camera_osd(&camera, lines);
    assert(strcmp(lines[0], "CAM STANDBY") == 0);
    assert(strcmp(lines[1], "CAM BAT 84%") == 0);
    bf_record_policy_t policy = {0};
    assert(bf_record_policy_step(&policy, 0, true, false, &camera) == BF_RECORD_NONE);
    assert(bf_record_policy_step(&policy, 200, true, false, &camera) == BF_RECORD_NONE);
    assert(bf_record_policy_step(&policy, 300, true, true, &camera) == BF_RECORD_NONE);
    assert(bf_record_policy_step(&policy, 500, true, true, &camera) == BF_RECORD_START);
    camera.recording = true;
    bf_camera_osd(&camera, lines);
    assert(strcmp(lines[0], "CAM REC") == 0);
    camera.recording_valid = false;
    bf_camera_osd(&camera, lines);
    assert(strcmp(lines[0], "CAM STATUS ?") == 0);
    camera.phase = CAMERA_PHASE_RECONNECTING;
    bf_camera_osd(&camera, lines);
    assert(strcmp(lines[0], "CAM NO LINK") == 0 && strcmp(lines[1], "CAM BAT --") == 0);
}

static void hilight_tests(void)
{
    rr_settings_t s = rr_settings_defaults(40), decoded;
    s.hilight_user = 2;
    assert(rr_settings_encode(&s) == 0x01200050);
    assert(rr_settings_decode(0x01200050, &decoded) && decoded.hilight_user == 2);
    assert(!rr_settings_decode(0x01100050, &decoded) && !rr_settings_decode(0x01500050, &decoded));
    bf_mode_map_t map;
    assert(bf_mode_map_parse(&map, 40, (uint8_t[]){0, 27, 40, 41, 42, 42}, 6));
    assert(map.user_bits[0] == 2 && map.user_bits[1] == 3 && map.user_bits[2] < 0 && map.user_bits[3] < 0);
    bf_automation_t p = {0};
    camera_controller_state_t c = {.protocol = CAMERA_PROTOCOL_GOPRO, .phase = CAMERA_PHASE_READY,
        .recording = true, .recording_valid = true};
#define TAG(t, active) bf_hilight_step(&p, t, true, active, &s, &c)
    assert(!TAG(0, true) && !TAG(250, true));
    assert(!TAG(300, false) && !TAG(500, false) && !TAG(600, true) && !TAG(799, true));
    assert(TAG(800, true) && !TAG(1100, true));
    assert(!TAG(1200, false) && !TAG(1400, false));
    assert(!bf_hilight_step(&p, 1500, false, true, &s, &c));
    assert(!TAG(1600, true) && !TAG(1800, true)); /* failsafe recovery with button held */
    assert(!TAG(1900, false) && !TAG(2100, false) && !TAG(2200, true));
    c.command_pending = true;
    assert(!TAG(2400, true));
    c.command_pending = false;
    assert(!TAG(2600, true) && !TAG(2800, true));
    for (unsigned i = 0; i < 5; ++i) {
        c.recording = i != 0; c.recording_valid = i != 1;
        c.protocol = i == 2 ? CAMERA_PROTOCOL_DJI_RSDK : CAMERA_PROTOCOL_GOPRO;
        s.record_mode = i == 3 ? RR_RECORD_OFF : RR_RECORD_USER;
        s.hilight_user = i == 4 ? 0 : 2;
        assert(!TAG(3000, false) && !TAG(3200, false) && !TAG(3300, true) && !TAG(3500, true));
    }
#undef TAG
}

int main(void)
{
    unsigned elapsed = 0;
    for (unsigned attempt = 0; attempt <= 10; ++attempt) {
        assert(elapsed == (attempt == 0 ? 0 : attempt == 1 ? 100 : (attempt - 1) * 500));
        elapsed += gopro_hardware_retry_ms(attempt);
    }
    assert(elapsed == 4500 && !gopro_hardware_retry_ms(11));
    storage_tests();
    packet_tests(); capability_tests(); request_tests(); status_tests(); telemetry_tests();
    wide_status_tests(); wide_format_tests(); advertisement_tests(); bridge_tests(); hilight_tests();
    puts("GoPro capabilities, 1/2-byte IDs, packets, status, advertisement and Betaflight integration tests passed");
    return 0;
}
