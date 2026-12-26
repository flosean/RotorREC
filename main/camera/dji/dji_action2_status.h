#pragma once

#include "dji_duml.h"
#include "../camera_types.h"

/* Optional replies are polled, never inferred from Nano's 02/80 layout.
 * The adapter serializes access to this plain data with its snapshot lock. */
enum { A2_MODE = 0xeb, A2_FORMAT = 0x19, A2_SPACE = 0x71, A2_VIDEO = 1, A2_PHOTO = 5 };

typedef struct {
    uint16_t sequence;
    bool pending, answered;
    uint32_t sent_ms;
} a2_query_t;

typedef struct {
    a2_query_t mode_query, format_query, space_query;
    uint32_t mode_ms, format_ms, space_ms, battery_ms;
    bool has_mode, has_format, has_space, has_battery;
    bool space_supported; /* Retain capability when a mode change invalidates the values. */
    uint8_t mode, resolution, fps, battery;
    uint32_t total_mb, free_mb, remaining_s;
    uint16_t mv;
    int16_t temp_c10;
    int32_t ma;
} action2_status_t;

a2_query_t *action2_query(action2_status_t *s, uint8_t id);
bool action2_read_reply(action2_status_t *s, const duml_frame_t *f, uint32_t now);
bool action2_read_battery(action2_status_t *s, const uint8_t *p, size_t n, uint32_t now);
bool action2_snapshot(const action2_status_t *s, uint32_t now, bool idle, camera_snapshot_t *v);
