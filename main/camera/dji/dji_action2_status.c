#include "dji_action2_status.h"
#include <stdio.h>
#include <string.h>

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return le16(p) | ((uint32_t)le16(p + 2) << 16);
}

a2_query_t *action2_query(action2_status_t *s, uint8_t id)
{
    switch (id) {
    case A2_MODE: return &s->mode_query;
    case A2_FORMAT: return &s->format_query;
    case A2_SPACE: return &s->space_query;
    default: return NULL;
    }
}

bool action2_read_reply(action2_status_t *s, const duml_frame_t *f, uint32_t now)
{
    a2_query_t *q = action2_query(s, f->command_id);
    if (!q || !q->pending || q->sequence != f->sequence || now - q->sent_ms >= 1500) return false;
    q->pending = false;
    const uint8_t *p = f->payload;
    size_t n = f->payload_length;
    if (!n || p[0] != 0) return false;
    switch (f->command_id) {
    case A2_MODE:
        if (n < 10 || p[9] == 0xff) return false;
        if (!s->has_mode || s->mode != p[9]) {
            s->has_format = s->has_space = false;
            s->format_query.pending = s->space_query.pending = false;
        }
        s->mode = p[9];
        s->mode_ms = now;
        s->has_mode = true;
        q->answered = true;
        return true;
    case A2_FORMAT:
        if (n < 3 || !s->has_mode || s->mode != A2_VIDEO) return false;
        s->resolution = p[1];
        s->fps = p[2];
        s->format_ms = now;
        s->has_format = true;
        return true;
    case A2_SPACE: {
        /* 02/71 reports the selected medium. Byte 1 does not reliably
         * distinguish the internal store from a module's microSD. */
        if (n < 18) return false;
        uint32_t total = le32(p + 2), available = le32(p + 6);
        if (total == UINT32_MAX || available > total) return false;
        s->total_mb = total;
        s->free_mb = available;
        s->remaining_s = le32(p + 14);
        s->space_ms = now;
        s->space_supported = s->has_space = true;
        q->answered = true;
        return true;
    }
    default: return false;
    }
}

bool action2_read_battery(action2_status_t *s, const uint8_t *p, size_t n, uint32_t now)
{
    /* The query reply includes a result byte before the battery struct. */
    if (n < 22 || p[0] != 0 || p[21] > 100) return false;
    s->battery = p[21];
    s->mv = le16(p + 2);
    s->ma = (int32_t)le32(p + 6);
    s->temp_c10 = (int16_t)le16(p + 18);
    s->battery_ms = now;
    s->has_battery = true;
    return true;
}

static bool format_video(const action2_status_t *s, char out[21])
{
    const char *size, *ratio;
    switch (s->resolution) {
    case 0x10: size = "4K"; ratio = " 16:9"; break;
    case 0x41: size = "4K"; ratio = " 4:3"; break;
    case 0x2d: size = "2.7K"; ratio = " 16:9"; break;
    case 0x5f: size = "2.7K"; ratio = " 4:3"; break;
    case 0x0a: size = "1080P"; ratio = ""; break;
    default: return false;
    }
    static const uint8_t fps[] = {0, 0, 0, 30, 48, 50, 60, 120, 0, 0, 100};
    if (s->fps >= sizeof(fps) || !fps[s->fps]) return false;
    snprintf(out, 21, "%s%u%s", size, fps[s->fps], ratio);
    return true;
}

bool action2_snapshot(const action2_status_t *s, uint32_t now, bool idle, camera_snapshot_t *v)
{
    *v = (camera_snapshot_t){0};
    if (s->has_mode && now - s->mode_ms < 6000) {
        v->mode_valid = true;
        v->video_mode = s->mode == A2_VIDEO;
        v->photo_mode = s->mode == A2_PHOTO;
        strcpy(v->mode, v->video_mode ? "VIDEO" : v->photo_mode ? "PHOTO" : "OTHER");
        if (v->video_mode && s->has_format && now - s->format_ms < 6000)
            v->parameters_valid = format_video(s, v->parameters);
    }
    if (idle && s->has_space && now - s->space_ms < 7500) {
        v->total_capacity_valid = s->total_mb != 0;
        v->remain_capacity_valid = true;
        v->total_capacity = s->total_mb;
        v->remain_capacity = s->free_mb;
        v->remain_time_valid = v->video_mode && s->remaining_s != UINT32_MAX;
        v->remain_time = s->remaining_s;
        v->storage_valid = s->total_mb != 0;
        v->storage = s->free_mb == 0 ? 1 : 0;
    }
    if (!s->has_battery || now - s->battery_ms >= 10000) return false;
    v->battery = s->battery;
    v->battery_mv = s->mv;
    v->battery_mv_valid = s->mv >= 2000 && s->mv <= 5000;
    v->battery_temp_c10 = s->temp_c10;
    v->battery_temp_valid = v->battery_mv_valid && s->temp_c10 >= -400 && s->temp_c10 <= 1000;
    /* Experimental signed current. Never use it to authorize a command. */
    v->battery_ma = s->ma;
    v->battery_ma_valid = v->battery_mv_valid && s->ma >= -15000 && s->ma <= 15000 && s->ma != -1;
    return true;
}
