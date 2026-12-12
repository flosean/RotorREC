#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// Parse one AD block at a time. An incomplete field cannot borrow bytes from
// the scan response. Names and the shared FFF0 service don't identify a Nano.
static inline bool nano_scan_matches(const uint8_t *ad, size_t size)
{
    while (size > 0) {
        size_t len = ad[0];
        if (!len || len >= size) break;
        if (ad[1] == 0xff && len >= 3 && ad[2] == 0xaa && ad[3] == 0x08) {
            const uint8_t *payload = ad + 4;
            size_t n = len - 3;
            // Product-type advertisements carry OW001 (222) instead of a state.
            if (n >= 12 && (payload[5] & 0x04)) {
                return payload[10] == 222 && payload[11] == 0;
            }
            // Classic model 0x0019, six MAC bytes, then 02 awake / 03 asleep.
            return n >= 10 && payload[0] == 0x19 && payload[1] == 0 && payload[9] == 2;
        }
        ad += len + 1;
        size -= len + 1;
    }
    return false;
}

static inline bool nano_same_peer(const uint8_t *a, uint8_t type_a, const uint8_t *b, uint8_t type_b)
{
    return type_a == type_b && memcmp(a, b, 6) == 0;
}
