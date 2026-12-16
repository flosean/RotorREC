#include "settings.h"
#include <string.h>

rr_settings_t rr_settings_defaults(uint8_t user_mode_id)
{
    return (rr_settings_t){.user_mode_id = user_mode_id, .gopro_auto_wake = true, .osd_lines = 2,
        .led_percent = 5, .low_battery_percent = 0, .record_mode = RR_RECORD_USER,
        .stop_delay_seconds = 5, .auto_record = true, .auto_stop = true,
        .heads_up_warnings = true};
}

bool rr_settings_valid(const rr_settings_t *s)
{
    return s && s->user_mode_id >= 40 && s->user_mode_id <= 43 &&
        s->hilight_user <= 4 && s->hilight_user + 39 != s->user_mode_id &&
        (s->osd_lines == 2 || s->osd_lines == 4) &&
        s->led_percent >= 1 && s->led_percent <= 100 &&
        s->low_battery_percent <= 100 && (s->osd_lines != 4 || s->owns_extra_lines) &&
        s->record_mode >= RR_RECORD_USER && s->record_mode <= RR_RECORD_OFF &&
        s->stop_delay_seconds <= 30 && s->low_remaining_seconds <= 3600;
}

uint32_t rr_settings_encode(const rr_settings_t *s)
{
    if (!rr_settings_valid(s)) return 0;
    return 0x01000000U | (uint32_t)(s->user_mode_id - 40) |
        (s->osd_lines == 4 ? 4U : 0U) | (s->link_paused ? 8U : 0U) |
        ((uint32_t)s->led_percent << 4) | ((uint32_t)s->low_battery_percent << 11) |
        (s->owns_extra_lines ? (1U << 18) : 0U) | (s->action2_auto_video ? (1U << 19) : 0U) |
        ((uint32_t)s->hilight_user << 20) |
        (s->gopro_auto_wake ? 0 : 1U << 23);
}

bool rr_settings_decode(uint32_t raw, rr_settings_t *s)
{
    if (!s || (raw & 0xff000000U) != 0x01000000U) return false;
    rr_settings_t candidate = rr_settings_defaults((uint8_t)(40 + (raw & 3)));
    candidate.osd_lines = (raw & 4) ? 4 : 2;
    candidate.link_paused = (raw & 8) != 0;
    candidate.led_percent = (uint8_t)((raw >> 4) & 127);
    candidate.low_battery_percent = (uint8_t)((raw >> 11) & 127);
    candidate.gopro_auto_wake = (raw & (1U << 23)) == 0;
    candidate.hilight_user = (uint8_t)((raw >> 20) & 7);
    candidate.owns_extra_lines = (raw & (1U << 18)) != 0;
    candidate.action2_auto_video = (raw & (1U << 19)) != 0;
    if (!rr_settings_valid(&candidate)) return false;
    *s = candidate;
    return true;
}

uint32_t rr_control_encode(const rr_settings_t *s)
{
    if (!rr_settings_valid(s)) return 0;
    return 0x01000000U | (uint32_t)s->record_mode | ((uint32_t)s->stop_delay_seconds << 3) |
        (s->auto_record ? 1U << 8 : 0) | (s->auto_stop ? 1U << 9 : 0) |
        ((uint32_t)s->low_remaining_seconds << 10) | (s->heads_up_warnings ? 1U << 22 : 0);
}

bool rr_control_decode(uint32_t raw, rr_settings_t *s)
{
    if (!s || (raw & 0xff800000U) != 0x01000000U) return false;
    rr_settings_t next = *s;
    next.record_mode = (rr_record_mode_t)(raw & 7);
    next.stop_delay_seconds = (uint8_t)((raw >> 3) & 31);
    next.auto_record = (raw & (1U << 8)) != 0;
    next.auto_stop = (raw & (1U << 9)) != 0;
    next.low_remaining_seconds = (uint16_t)((raw >> 10) & 4095);
    next.heads_up_warnings = (raw & (1U << 22)) != 0;
    if (!rr_settings_valid(&next)) return false;
    *s = next;
    return true;
}

static const char *const rr_osd_tokens[] = {
    "{state}", "{battery}", "{elapsed}", "{remaining}", "{format}", "{space}", "{mode}",
    "{preset}", "{tags}", "{eis}", "{voltage}", "{bat_temp}", "{current}", "{total}"
};

_Static_assert(sizeof(rr_osd_tokens) / sizeof(rr_osd_tokens[0]) == RR_OSD_TOKEN_COUNT, "OSD token count");

int rr_osd_token(const char *text, unsigned *offset)
{
    for (int t = 0; t < RR_OSD_TOKEN_COUNT; ++t) {
        size_t n = strlen(rr_osd_tokens[t]);
        if (strncmp(text + *offset, rr_osd_tokens[t], n) == 0) {
            *offset += (unsigned)n;
            return t;
        }
    }
    return -1;
}

bool rr_osd_layout_valid(const rr_osd_layout_t *layout)
{
    if (!layout || layout->version != 1) return false;
    for (unsigned row = 0; row < 4; ++row) {
        const char *text = layout->rows[row];
        if (!memchr(text, 0, 64)) return false;
        unsigned count = 0;
        for (unsigned i = 0; text[i];) {
            if ((unsigned char)text[i] < 32 || (unsigned char)text[i] > 126 || text[i] == '}') return false;
            if (text[i] != '{') { ++i; continue; }
            if (++count > 8 || rr_osd_token(text, &i) < 0) return false;
        }
    }
    return true;
}
