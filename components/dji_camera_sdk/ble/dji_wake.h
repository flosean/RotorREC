#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* NVS peer format is six display-order bytes followed by the BLE address type.
 * The type is checked locally. DJI's wake packet carries only the six bytes. */
static inline bool dji_wake_peer_valid(const uint8_t peer[7])
{
    static const uint8_t empty[6] = {0}, broadcast[6] = {255,255,255,255,255,255};
    return peer && peer[6] <= 1 && memcmp(peer, empty, 6) && memcmp(peer, broadcast, 6);
}

/* Called only from the camera worker while owning the radio. */
bool dji_wake_broadcast(const uint8_t peer[7], bool (*allowed)(void));
void dji_wake_retry_stop(void);
unsigned dji_wake_broadcast_count(void);
#ifdef ESP_PLATFORM
#include "esp_gap_ble_api.h"
void dji_wake_gap(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param);
#endif
