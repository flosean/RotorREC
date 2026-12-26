#include "bf_control.h"

#include <stdio.h>
#include <string.h>

bool bf_api_supported(const uint8_t *payload, size_t length)
{
    /* Known BF API major only; do not assume future major layouts are compatible. */
    return length >= 3 && payload[0] == 0 && payload[1] == 1 && payload[2] >= 47;
}

bool bf_mode_map_parse(bf_mode_map_t *map, uint8_t permanent_id,
                       const uint8_t *payload, size_t length)
{
    *map = (bf_mode_map_t) { .mode_bit = -1, .failsafe_bit = -1, .arm_bit = -1 };
    if (length == 0 || length > 128 || (permanent_id != 0 && (permanent_id < 40 || permanent_id > 43))) {
        return false;
    }
    for (unsigned i = 0; i < 4; ++i) map->user_bits[i] = -1;
    for (size_t i = 0; i < length; ++i) {
        if (payload[i] >= 40 && payload[i] <= 43) {
            int *bit = &map->user_bits[payload[i] - 40];
            *bit = *bit == -1 ? (int)i : -2; /* Ambiguous mappings cannot trigger tags. */
        }
        if (payload[i] == permanent_id) {
            if (map->mode_bit >= 0) return false;
            map->mode_bit = (int)i;
        }
        if (payload[i] == 27) {
            if (map->failsafe_bit >= 0) return false;
            map->failsafe_bit = (int)i;
        }
        if (payload[i] == 0) {
            if (map->arm_bit >= 0) return false;
            map->arm_bit = (int)i;
        }
    }
    return map->mode_bit >= 0 && map->failsafe_bit >= 0;
}

bool bf_mode_map_read(bf_mode_map_t *map, uint8_t permanent_id,
                     bool (*read_page)(uint8_t page, uint8_t ids[32], size_t *length))
{
    uint8_t ids[128], chunk[32];
    size_t used = 0;
    *map = (bf_mode_map_t){.mode_bit = -1, .failsafe_bit = -1, .arm_bit = -1};
    for (uint8_t page = 0; page <= 4; ++page) {
        size_t length = 0;
        if (!read_page(page, chunk, &length) || length > sizeof(chunk) ||
            length > sizeof(ids) - used) return false;
        memcpy(ids + used, chunk, length);
        used += length;
        if (length < sizeof(chunk)) return bf_mode_map_parse(map, permanent_id, ids, used);
    }
    return false;
}

static bool mode_flag(const uint8_t *payload, size_t extra_bytes, int bit, bool *value)
{
    if (bit < 0 || (size_t)bit >= 32 + extra_bytes * 8) return false;
    size_t offset = bit < 32 ? 6 + (size_t)bit / 8 : 16 + (size_t)(bit - 32) / 8;
    *value = (payload[offset] & (1U << (bit % 8))) != 0;
    return true;
}

bool bf_mode_status_parse(const bf_mode_map_t *map, const uint8_t *payload,
                          size_t length, bf_mode_status_t *status)
{
    if (length < 21) return false;
    size_t extra = payload[15] & 0x0f;
    if (length < 21 + extra || payload[16 + extra] < 5) return false;
    bool failsafe;
    if (!mode_flag(payload, extra, map->mode_bit, &status->active) ||
        !mode_flag(payload, extra, map->failsafe_bit, &failsafe)) return false;
    size_t off = 17 + extra;
    uint32_t disabled = (uint32_t)payload[off] | ((uint32_t)payload[off + 1] << 8) |
        ((uint32_t)payload[off + 2] << 16) | ((uint32_t)payload[off + 3] << 24);
    /* FAILSAFE, RX_FAILSAFE, BOXFAILSAFE. Other arming blocks do not block camera use. */
    status->failsafe = failsafe || (disabled & ((1U << 1) | (1U << 2) | (1U << 4))) != 0;
    status->armed = false;
    status->arm_valid = mode_flag(payload, extra, map->arm_bit, &status->armed);
    return true;
}

bf_record_action_t bf_record_policy_step(bf_record_policy_t *p, uint32_t now_ms,
                                         bool input_valid, bool active,
                                         const camera_controller_state_t *camera)
{
    if (!input_valid) {
        *p = (bf_record_policy_t) {0};
        return BF_RECORD_NONE;
    }
    if (!p->sample_valid || active != p->candidate) {
        p->sample_valid = true;
        p->candidate = active;
        p->since_ms = now_ms;
        /* Cancel an unexecuted older switch intent immediately. */
        p->pending = false;
        return BF_RECORD_NONE;
    }
    if ((uint32_t)(now_ms - p->since_ms) < 200) return BF_RECORD_NONE;
    if (!p->low_seen) {
        if (!active) {
            p->low_seen = true;
            p->stable = false;
        }
        return BF_RECORD_NONE;
    }
    if (active != p->stable) {
        p->stable = active;
        p->pending = true;
    }
    if (!p->pending || !camera_can_set_recording(camera, active)) return BF_RECORD_NONE;
    /* One explicit set request per stable edge. Never retry a blind toggle. */
    p->pending = false;
    if (camera->recording == active) return BF_RECORD_NONE;
    return active ? BF_RECORD_START : BF_RECORD_STOP;
}

void bf_automation_manual(bf_automation_t *p, uint32_t now, bool target)
{
    /* The physical/manual command already went to the camera. Keep its intent,
     * but do not let an ARM start undo an intentional manual stop. */
    p->user.pending = false;
    p->user_stop_deferred = false;
    p->stop_review = false;
    p->intent_valid = !target;
    p->target = target;
    p->stop_delay_active = false;
    p->attempted = true;
    p->attempted_ms = now;
    p->manual_override = true;
}

uint8_t bf_stop_delay_remaining(const bf_automation_t *p, uint32_t now,
                               const rr_settings_t *s)
{
    if (!p->stop_delay_active) return 0;
    uint32_t elapsed = now - p->stop_since_ms;
    uint32_t duration = (uint32_t)s->stop_delay_seconds * 1000;
    return elapsed >= duration ? 0 : (uint8_t)((duration - elapsed + 999) / 1000);
}

static bool button_pressed(bf_record_policy_t *b, uint32_t now, bool active)
{
    if (!b->sample_valid || active != b->candidate) {
        b->sample_valid = true; b->candidate = active; b->since_ms = now;
    } else if ((uint32_t)(now - b->since_ms) >= 200) {
        if (!active) b->low_seen = true;
        bool pressed = b->low_seen && active && !b->stable;
        b->stable = active;
        return pressed;
    }
    return false;
}

bool bf_hilight_step(bf_automation_t *p, uint32_t now, bool valid, bool active,
    const rr_settings_t *s, const camera_controller_state_t *c)
{
    if (!valid || !s->hilight_user || s->link_paused || s->record_mode == RR_RECORD_OFF ||
        c->protocol != CAMERA_PROTOCOL_GOPRO || c->phase != CAMERA_PHASE_READY ||
        !c->recording_valid || !c->recording || c->saving || c->command_pending) {
        p->hilight = (bf_record_policy_t){0};
        return false;
    }
    return button_pressed(&p->hilight, now, active);
}

bf_record_action_t bf_automation_step(bf_automation_t *p, uint32_t now,
    bool valid, const bf_mode_status_t *mode, const rr_settings_t *s,
    const camera_controller_state_t *c)
{
    p->button_blocked = p->start_retry = false;
    if (s->record_mode == RR_RECORD_OFF || s->link_paused) return BF_RECORD_NONE;
    /* A confirmed standby ends the old clip even if the FC is unavailable or
     * the delay has not expired. Never infer it from a stale/busy snapshot. */
    bool standby = camera_can_set_recording(c, false) && !c->recording &&
        !c->snapshot.starting && c->record_result != CAMERA_RECORD_STARTING;
    if (standby) {
        p->stop_review = false;
        if (p->intent_valid && !p->target) {
            p->intent_valid = false;
            p->user_stop_deferred = false;
            p->stop_delay_active = false;
        }
    }
    if (s->record_mode == RR_RECORD_USER) {
        bool was_high = p->user.stable;
        bf_record_action_t action = bf_record_policy_step(&p->user, now, valid && !mode->failsafe, mode->active, c);
        /* Commit the debounced falling edge even if the camera is offline.
         * The bridge persists the intent separately from transient FC samples. */
        if (was_high && p->user.pending && !p->user.stable) {
            p->user.pending = false;
            p->user_stop_deferred = true;
            p->intent_valid = true;
            p->target = false;
            p->attempted = false;
        }
        /* A new high edge supersedes even a durable STOP while the camera
         * is unavailable or already recording. A high boot level is not an edge. */
        if (!was_high && p->user.stable) {
            p->stop_review = false;
            p->user_stop_deferred = false;
            p->intent_valid = false;
            p->stop_delay_active = false;
        }
        if (action != BF_RECORD_NONE) {
            p->stop_review = false;
            p->user_stop_deferred = false;
            p->intent_valid = action == BF_RECORD_STOP;
            p->target = action == BF_RECORD_START;
            p->stop_delay_active = false;
            p->attempted = true; p->attempted_ms = now;
            return action;
        }
        /* After FC signal loss, recheck the switch before delivering a
         * deferred STOP. A stable HIGH cancels it without starting a clip. */
        if (p->user_stop_deferred && !p->user.low_seen) {
            if (p->user.sample_valid && p->user.candidate &&
                (uint32_t)(now - p->user.since_ms) >= 200) {
                p->intent_valid = false;
                p->user_stop_deferred = false;
            }
            return BF_RECORD_NONE;
        }
        /* Do not retry the previous STOP while a new high edge is settling. */
        if (p->user.low_seen && p->user.candidate && !p->user.stable) return BF_RECORD_NONE;
    }
    bool arm_mode = s->record_mode == RR_RECORD_ARM || s->record_mode == RR_RECORD_COMBI;
    if (!valid || mode->failsafe || (arm_mode && !mode->arm_valid)) {
        p->arm_sample_valid = false;
        p->user = (bf_record_policy_t){0};
        /* Preserve a real earlier disarm intent; invalid data cannot create one. */
        return BF_RECORD_NONE;
    }
    if (arm_mode) {
        if (!p->arm_sample_valid || mode->armed != p->arm_candidate) {
            p->arm_sample_valid = true;
            p->arm_candidate = mode->armed;
            p->arm_since_ms = now;
        } else if ((uint32_t)(now - p->arm_since_ms) >= 200 &&
                   (!p->arm_initialized || p->armed != mode->armed)) {
            bool initial = !p->arm_initialized;
            bool was_armed = p->arm_initialized && p->armed;
            p->arm_initialized = true;
            p->armed = mode->armed;
            p->attempted = false;
            if (p->armed) {
                p->stop_review = false;
                p->stop_delay_active = false;
                p->intent_valid = s->auto_record && (!initial || !p->manual_override);
                p->target = true;
                if (!initial) p->manual_override = false;
            } else if (was_armed) {
                p->intent_valid = s->auto_stop && !standby;
                p->target = false;
                p->stop_delay_active = p->intent_valid;
                p->stop_since_ms = now;
            }
        }
        /* Do not execute old stop intent during the re-arm debounce interval. */
        if (!p->arm_initialized || p->arm_candidate != p->armed ||
            (uint32_t)(now - p->arm_since_ms) < 200) return BF_RECORD_NONE;
    }
    bool ready = camera_can_request_recording(c);
    bool pressed = (s->record_mode == RR_RECORD_BUTTON || s->record_mode == RR_RECORD_COMBI) &&
        button_pressed(&p->user, now, mode->active);
    p->button_blocked = pressed && !ready;
    if (pressed && ready) {
        p->stop_review = false;
        p->target = p->stop_delay_active ? true : !c->recording;
        p->intent_valid = true;
        p->stop_delay_active = false;
        p->attempted = false;
    }
    if (p->stop_delay_active) {
        if (bf_stop_delay_remaining(p, now, s)) return BF_RECORD_NONE;
        p->stop_delay_active = false;
    }
    if (!p->intent_valid || !camera_can_set_recording(c, p->target)) return BF_RECORD_NONE;
    p->user_stop_deferred = false;
    if (c->recording == p->target) {
        if (!p->target) p->intent_valid = false;
        return BF_RECORD_NONE;
    }
    if (p->attempted && (uint32_t)(now - p->attempted_ms) < 20000) return BF_RECORD_NONE;
    p->start_retry = p->target && p->attempted;
    p->attempted = true; p->attempted_ms = now;
    return p->target ? BF_RECORD_START : BF_RECORD_STOP;
}

static bool battery_available(const camera_controller_state_t *camera)
{
    return camera->phase == CAMERA_PHASE_READY && camera->battery_valid && camera->snapshot.battery <= 100;
}

static void osd_storage(const camera_controller_state_t *camera, bool valid, char text[17])
{
    const char *store = camera->protocol == CAMERA_PROTOCOL_DJI_NANO ? "INT" :
                        camera->protocol == CAMERA_PROTOCOL_DJI_ACTION2 ? "MEM" : "SD";
    if (valid && camera->snapshot.remain_capacity_valid)
        snprintf(text, 17, "%s %luMB", store, (unsigned long)camera->snapshot.remain_capacity);
    else
        snprintf(text, 17, "%s --", store);
}

void bf_camera_osd(const camera_controller_state_t *camera, char lines[2][17])
{
    if (camera->protocol == CAMERA_PROTOCOL_DJI_NANO && camera->phase == CAMERA_PHASE_VERIFYING) {
        snprintf(lines[0], 17, "NANO PAIR %04u", camera->pairing_code);
        strcpy(lines[1], "CHECK CAMERA");
        return;
    }
    bool connected = camera->phase == CAMERA_PHASE_READY;
    const char *state = !connected ? "CAM NO LINK" :
        camera->snapshot.valid && camera->snapshot.starting ? "REC STARTING" :
        !camera->recording_valid ? "CAM STATUS ?" :
        camera->saving ? "CAM BUSY" : camera->recording ? "CAM REC" : "CAM STANDBY";
    const char *alert = camera_alert(camera);
    if (!*alert && camera->stop_delay_remaining)
        snprintf(lines[0], 17, "REC STOP IN %uS", camera->stop_delay_remaining);
    else
        snprintf(lines[0], 17, "%s", *alert ? alert : state);
    if (battery_available(camera)) {
        snprintf(lines[1], 17, "CAM BAT %u%%", (unsigned)camera->snapshot.battery);
    } else {
        snprintf(lines[1], 17, "CAM BAT --");
    }
}

static void osd_duration(uint32_t seconds, char text[10])
{
    if (seconds < 3600)
        snprintf(text, 10, "%02lu:%02lu", (unsigned long)(seconds / 60), (unsigned long)(seconds % 60));
    else if (seconds < 360000)
        snprintf(text, 10, "%02lu:%02lu:%02lu", (unsigned long)(seconds / 3600),
                 (unsigned long)((seconds / 60) % 60), (unsigned long)(seconds % 60));
    else
        snprintf(text, 10, "%luH", (unsigned long)(seconds / 3600));
}

void bf_camera_osd_configured(const camera_controller_state_t *camera,
                             const rr_settings_t *settings, bf_osd_state_t *state,
                             char lines[4][17])
{
    memset(lines, 0, 4 * 17);
    if (settings->link_paused || camera->phase == CAMERA_PHASE_LINK_PAUSED) {
        state->low_battery = false;
        return;
    }
    bf_camera_osd(camera, lines);
    bool connected = camera->phase == CAMERA_PHASE_READY;
    bool battery = battery_available(camera);
    unsigned threshold = settings->low_battery_percent;
    unsigned recovery = threshold > 97 ? 100 : threshold + 3;
    if (!battery || !threshold) state->low_battery = false;
    else if (camera->snapshot.battery <= threshold) state->low_battery = true;
    else if (camera->snapshot.battery >= recovery) state->low_battery = false;
    if (state->low_battery)
        snprintf(lines[1], 17, "LOW BAT %u%%", (unsigned)camera->snapshot.battery);
    if (settings->osd_lines != 4) return;

    bool telemetry = connected && camera->snapshot.valid;
    if (telemetry && camera_can_request_recording(camera) && camera->recording &&
        camera->snapshot.record_time_valid && !camera->stop_delay_remaining && !*camera_alert(camera)) {
        char elapsed[10];
        osd_duration(camera->snapshot.record_time, elapsed);
        if (camera->snapshot.record_time_estimated) snprintf(lines[0], 17,
            strlen(elapsed) > 7 ? "REC ~%.8s" : "CAM REC ~%.7s", elapsed);
        else snprintf(lines[0], 17, "CAM REC %.8s", elapsed);
    }
    if (!state->low_battery && battery && telemetry && camera->snapshot.remain_time_valid) {
        char remaining[10];
        osd_duration(camera->snapshot.remain_time, remaining);
        snprintf(lines[1], 17, "B%u%% R%.8s", (unsigned)camera->snapshot.battery, remaining);
    }
    snprintf(lines[2], 17, "CAM SETTINGS --");
    if (telemetry && camera->snapshot.parameters_valid && camera->snapshot.parameters[0]) {
        /* Bounded ASCII; vendor strings need not be NUL terminated. */
        unsigned i = 0;
        for (; i < 16 && camera->snapshot.parameters[i]; ++i) {
            unsigned char c = (unsigned char)camera->snapshot.parameters[i];
            lines[2][i] = c >= 32 && c <= 126 ? (char)c : '?';
        }
        lines[2][i] = '\0';
    }
    osd_storage(camera, telemetry, lines[3]);
}

void bf_camera_osd_layout(const camera_controller_state_t *camera,
    const rr_settings_t *settings, bf_osd_state_t *state, const rr_osd_layout_t *layout,
    char lines[4][17])
{
    bf_camera_osd_configured(camera, settings, state, lines);
    if (camera->protocol == CAMERA_PROTOCOL_DJI_NANO && camera->phase == CAMERA_PHASE_VERIFYING) return;
    if (settings->link_paused || camera->phase == CAMERA_PHASE_LINK_PAUSED || !rr_osd_layout_valid(layout)) return;
    if (!layout->rows[0][0] && !layout->rows[1][0] &&
        (settings->osd_lines == 2 || (!layout->rows[2][0] && !layout->rows[3][0]))) return;
    char values[RR_OSD_TOKEN_COUNT][21] = {{0}};
    snprintf(values[0], sizeof(values[0]), "%s", lines[0]);
    const camera_snapshot_t *v = &camera->snapshot;
    bool valid = camera->phase == CAMERA_PHASE_READY && v->valid;
    if (battery_available(camera))
        snprintf(values[1], sizeof(values[1]), "%s%u%%", state->low_battery ? "LOW BAT " : "B", v->battery);
    else strcpy(values[1], "B--");
    char duration[10];
    if (valid && !v->starting && v->record_time_valid) {
        osd_duration(v->record_time, duration);
        snprintf(values[2], sizeof(values[2]), "%s%s", v->record_time_estimated ? "~" : "", duration);
    } else strcpy(values[2], "--");
    if (valid && v->remain_time_valid) {
        osd_duration(v->remain_time, duration);
        snprintf(values[3], sizeof(values[3]), "R%s", duration);
    } else strcpy(values[3], "R--");
    snprintf(values[4], sizeof(values[4]), "%.20s", valid && v->parameters_valid ? v->parameters : "FORMAT --");
    osd_storage(camera, valid, values[5]);
    snprintf(values[6], sizeof(values[6]), "%.20s", valid && v->mode_valid ? v->mode : "MODE --");
    if (valid && v->preset_valid)
        snprintf(values[7], sizeof(values[7]), "%s%lu", camera->protocol == CAMERA_PROTOCOL_DJI_RSDK ? "C" : "P",
                 (unsigned long)v->preset);
    else strcpy(values[7], "--");
    if (valid && v->hilights_valid)
        snprintf(values[8], sizeof(values[8]), "H%u", v->hilights);
    else strcpy(values[8], "H--");
    snprintf(values[9], sizeof(values[9]), "%.4s", valid && v->eis[0] ? v->eis : "--");
    if (valid && v->battery_mv_valid) {
        unsigned cv = (v->battery_mv + 5U) / 10U;
        snprintf(values[10], sizeof(values[10]), "%u.%02uV", cv / 100, cv % 100);
    } else strcpy(values[10], "--");
    if (valid && v->battery_temp_valid) {
        int temp = v->battery_temp_c10;
        int magnitude = temp < 0 ? -temp : temp;
        snprintf(values[11], sizeof(values[11]), "%s%d.%dC", temp < 0 ? "-" : "", magnitude / 10, magnitude % 10);
    } else strcpy(values[11], "--");
    if (valid && v->battery_ma_valid)
        snprintf(values[12], sizeof(values[12]), "%ldmA", (long)v->battery_ma);
    else strcpy(values[12], "--");
    if (valid && v->total_capacity_valid)
        snprintf(values[13], sizeof(values[13]), "%luMB", (unsigned long)v->total_capacity);
    else strcpy(values[13], "--");
    for (unsigned row = 0; row < settings->osd_lines; ++row) {
        if (!layout->rows[row][0]) continue;
        unsigned used = 0;
        for (unsigned i = 0; layout->rows[row][i] && used < 16;) {
            if (layout->rows[row][i] != '{') { lines[row][used++] = layout->rows[row][i++]; continue; }
            int token = rr_osd_token(layout->rows[row], &i);
            if (token < 0) break;
            for (unsigned j = 0; values[token][j] && used < 16; ++j) {
                unsigned char c = (unsigned char)values[token][j];
                lines[row][used++] = c >= 32 && c <= 126 ? (char)c : '?';
            }
        }
        lines[row][used] = 0;
    }
    /* Safety messages always own row 1, even if the user moved or removed {state}. */
    if (*camera_alert(camera) || camera->stop_delay_remaining || (valid && v->starting))
        snprintf(lines[0], 17, "%.16s", values[0]);
}
