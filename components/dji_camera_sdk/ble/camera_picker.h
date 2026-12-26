#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* A read-only scan never opens a GATT connection. A choice belongs to one
 * completed list. The peer key includes both the address and BLE address type. */
typedef enum {
    PICK_IDLE, PICK_WAITING, PICK_SCANNING, PICK_READY, PICK_QUEUED, PICK_PAIRING,
    PICK_SAVED, PICK_FAILED, PICK_SCAN_ERROR, PICK_SAVE_ERROR
} picker_phase_t;
bool picker_begin(uint32_t now);
void picker_cancel(void);
int picker_report(char *out, size_t size, uint32_t now);
bool picker_choose(uint32_t id, unsigned slot, uint32_t now);
bool picker_busy(void);
bool picker_used(void);
void picker_unavailable(void);
void picker_tick(uint32_t now);
bool picker_pairing(void);
void picker_finish(bool verified, bool stored);

/* Serialize background connection attempts with the scan-only GAP callbacks. */
typedef enum { PICK_BLOCKED, PICK_NORMAL, PICK_SELECTED } picker_link_t;
picker_link_t picker_link_begin(bool explicit_pair, uint8_t peer[7]);
void picker_link_end(void);
bool picker_matches(const uint8_t address[6], uint8_t type);
#ifdef ESP_PLATFORM
#include "esp_gap_ble_api.h"
bool picker_gap(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p, bool matches);
#endif
