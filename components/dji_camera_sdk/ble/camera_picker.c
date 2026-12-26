#include "camera_picker.h"
#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
#define LOCK() portENTER_CRITICAL(&mux)
#define UNLOCK() portEXIT_CRITICAL(&mux)
#else
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
#endif

enum { LIMIT = 8 };
typedef struct { uint8_t key[7]; int rssi; char name[25]; } candidate_t;
static struct {
    picker_phase_t phase;
    bool link, scanning, unavailable;
    uint32_t id, started, radio_started;
    unsigned count, slot;
    candidate_t list[LIMIT];
} pick;

static bool pairing(void) { return pick.phase == PICK_QUEUED || pick.phase == PICK_PAIRING; }
bool picker_pairing(void) { LOCK(); bool active = pairing(); UNLOCK(); return active; }
/* Once the user has asked to choose, don't silently pair with an arbitrary
 * camera on a background retry. Saved reconnects and BOOT still work. */
bool picker_used(void) { LOCK(); bool used = pick.id != 0; UNLOCK(); return used; }
/* A failed adapter startup has no worker to take a queued choice. */
void picker_unavailable(void)
{
    LOCK();
    pick.unavailable = true;
    if (pairing()) pick.phase = PICK_FAILED;
    else if (pick.phase != PICK_IDLE) pick.phase = PICK_SCAN_ERROR;
    UNLOCK();
}
bool picker_busy(void)
{
    LOCK();
    bool busy = pick.scanning || pick.phase == PICK_WAITING || pick.phase == PICK_READY || pairing();
    UNLOCK();
    return busy;
}

bool picker_begin(uint32_t now)
{
    LOCK();
    bool ok = !pick.unavailable && !pairing() && pick.phase != PICK_SCANNING && pick.phase != PICK_WAITING;
    if (ok) {
        pick.phase = PICK_WAITING;
        pick.started = now;
        pick.count = 0;
        if (!++pick.id) ++pick.id;
    }
    UNLOCK();
    return ok;
}

void picker_cancel(void)
{
    LOCK();
    /* Let a short radio scan drain before allowing another connection. */
    if (!pairing()) { pick.phase = PICK_IDLE; pick.count = 0; }
    UNLOCK();
}

static void read_name(char name[25], const uint8_t *p, size_t size)
{
    while (size && *p && *p < size) {
        size_t len = *p;
        if (len > 1 && (p[1] == 9 || (p[1] == 8 && !name[0]))) {
            size_t n = len - 1 < 24 ? len - 1 : 24;
            for (size_t i = 0; i < n; ++i) {
                unsigned char c = p[i+2];
                name[i] = c >= 32 && c <= 126 && c != '"' && c != '\\' ? (char)c : '?';
            }
            name[n] = 0;
        }
        size -= len + 1;
        p += len + 1;
    }
}

static void observe(const uint8_t address[6], uint8_t type, int rssi,
                    const uint8_t *data, size_t adv, size_t rsp)
{
    if (type > 1 || rssi < -127 || rssi > 20 || !memcmp(address, (uint8_t[6]){0}, 6)) return;
    candidate_t item = {.rssi = rssi};
    memcpy(item.key, address, 6);
    item.key[6] = type;
    read_name(item.name, data, adv);
    read_name(item.name, data + adv, rsp);
    LOCK();
    if (pick.phase == PICK_SCANNING) {
        unsigned i = 0;
        while (i < pick.count && memcmp(item.key, pick.list[i].key, 7)) ++i;
        if (i < pick.count) {
            if (!item.name[0]) memcpy(item.name, pick.list[i].name, sizeof(item.name));
            memmove(&pick.list[i], &pick.list[i+1], (pick.count - i - 1) * sizeof(item));
            --pick.count;
        }
        i = 0;
        while (i < pick.count && pick.list[i].rssi >= rssi) ++i;
        if (i < LIMIT) {
            if (pick.count < LIMIT) ++pick.count;
            memmove(&pick.list[i+1], &pick.list[i], (pick.count - i - 1) * sizeof(item));
            pick.list[i] = item;
        }
    }
    UNLOCK();
}

static void scan_end(bool ok)
{
    LOCK();
    pick.scanning = false;
    if (pick.phase == PICK_SCANNING) pick.phase = ok ? PICK_READY : PICK_SCAN_ERROR;
    UNLOCK();
}

#ifdef ESP_PLATFORM
static esp_ble_scan_params_t params = {
    .scan_type = BLE_SCAN_TYPE_ACTIVE, .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL, .scan_interval = 0x50, .scan_window = 0x30,
    .scan_duplicate = BLE_SCAN_DUPLICATE_ENABLE,
};
bool picker_gap(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p, bool matches)
{
    LOCK(); bool owned = pick.scanning; UNLOCK();
    if (!owned) return false;
    switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
        if (p->scan_param_cmpl.status != ESP_BT_STATUS_SUCCESS || esp_ble_gap_start_scanning(5) != ESP_OK)
            scan_end(false);
        break;
    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
        if (p->scan_start_cmpl.status != ESP_BT_STATUS_SUCCESS) scan_end(false);
        break;
    case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
        scan_end(false);
        break;
    case ESP_GAP_BLE_SCAN_RESULT_EVT:
        if (p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_CMPL_EVT) scan_end(true);
        else if (matches && p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT &&
                 p->scan_rst.adv_data_len + p->scan_rst.scan_rsp_len <= sizeof(p->scan_rst.ble_adv))
            observe(p->scan_rst.bda, p->scan_rst.ble_addr_type, p->scan_rst.rssi,
                    p->scan_rst.ble_adv, p->scan_rst.adv_data_len, p->scan_rst.scan_rsp_len);
        break;
    default: return false;
    }
    return true;
}
#endif

void picker_tick(uint32_t now)
{
    LOCK();
    if (pick.phase == PICK_WAITING && now - pick.started > 30000) pick.phase = PICK_SCAN_ERROR;
    if (pick.phase == PICK_READY && now - pick.started > 60000) pick.phase = PICK_IDLE;
    /* A cancelled scan can still own the radio until its completion event.
     * Recover from a lost callback well after the controller's 5 s limit. */
    if (pick.scanning && now - pick.radio_started > 12000) {
        pick.scanning = false;
        if (pick.phase == PICK_SCANNING) pick.phase = PICK_SCAN_ERROR;
    }
    UNLOCK();
}

int picker_report(char *out, size_t size, uint32_t now)
{
    static const char *const states[] = {"idle","waiting","scanning","ready","queued","pairing",
                                         "saved","failed","scan_error","save_error"};
    candidate_t snapshot[LIMIT];
    picker_tick(now);
    LOCK();
    bool start = pick.phase == PICK_WAITING && !pick.link && !pick.scanning;
    if (start) {
        pick.phase = PICK_SCANNING;
        pick.scanning = true;
        pick.radio_started = pick.started = now;
    }
    unsigned count = pick.phase == PICK_READY ? pick.count : 0;
    memcpy(snapshot, pick.list, count * sizeof(*snapshot));
    picker_phase_t phase = pick.phase;
    unsigned long id = pick.id;
    UNLOCK();
#ifdef ESP_PLATFORM
    if (start && esp_ble_gap_set_scan_params(&params) != ESP_OK) { scan_end(false); phase = PICK_SCAN_ERROR; }
#endif
    int n = snprintf(out, size, "{\"id\":%lu,\"state\":\"%s\",\"cameras\":[", id, states[phase]);
    for (unsigned i = 0; i < count; ++i) {
        if (n < 0 || (size_t)n >= size) return -1;
        candidate_t *c = &snapshot[i];
        n += snprintf(out+n, size-n, "%s{\"name\":\"%s\",\"address\":\"%02X:%02X:%02X:%02X:%02X:%02X\","
                      "\"type\":%u,\"rssi\":%d}", i ? "," : "", c->name, c->key[0], c->key[1],
                      c->key[2], c->key[3], c->key[4], c->key[5], c->key[6], c->rssi);
    }
    if (n < 0 || (size_t)n + 3 > size) return -1;
    memcpy(out+n, "]}", 3);
    return n + 2;
}

bool picker_choose(uint32_t id, unsigned slot, uint32_t now)
{
    LOCK();
    bool ok = pick.phase == PICK_READY && pick.id == id && slot < pick.count && now - pick.started <= 60000;
    if (ok) { pick.slot = slot; pick.phase = PICK_QUEUED; }
    UNLOCK();
    return ok;
}

picker_link_t picker_link_begin(bool explicit_pair, uint8_t peer[7])
{
    LOCK();
    picker_link_t mode = PICK_BLOCKED;
    if (!pick.link && !pick.scanning) {
        if (explicit_pair && pick.phase == PICK_QUEUED) {
            memcpy(peer, pick.list[pick.slot].key, 7);
            pick.phase = PICK_PAIRING;
            mode = PICK_SELECTED;
        } else if (!pairing() && pick.phase != PICK_WAITING && pick.phase != PICK_READY)
            mode = PICK_NORMAL;
        pick.link = mode != PICK_BLOCKED;
    }
    UNLOCK();
    return mode;
}

void picker_link_end(void) { LOCK(); pick.link = false; UNLOCK(); }
bool picker_matches(const uint8_t address[6], uint8_t type)
{
    LOCK();
    const uint8_t *key = pick.list[pick.slot].key;
    bool ok = pick.phase != PICK_PAIRING || (type == key[6] && !memcmp(address, key, 6));
    UNLOCK();
    return ok;
}

void picker_finish(bool verified, bool stored)
{
    LOCK();
    if (pairing()) pick.phase = !verified ? PICK_FAILED : stored ? PICK_SAVED : PICK_SAVE_ERROR;
    UNLOCK();
}
