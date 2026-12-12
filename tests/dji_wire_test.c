/* Exercise the R SDK wire codec and routing with two in-memory FreeRTOS queues. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dji_protocol_parser.h"
#include "custom_crc16.h"
#include "custom_crc32.h"

#define RR_DJI_WIRE_TEST
typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_INVALID_ARG, ESP_ERR_INVALID_STATE, ESP_ERR_NO_MEM, ESP_ERR_TIMEOUT };
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
typedef unsigned TickType_t;
#define pdTRUE 1
#define pdMS_TO_TICKS(ms) (ms)
static unsigned ticks;
static unsigned xTaskGetTickCount(void) { return ticks; }
typedef struct { unsigned count, capacity; size_t size; uint8_t items[2][64]; } queue_t;
typedef queue_t *QueueHandle_t;
static QueueHandle_t xQueueCreate(unsigned capacity, size_t size)
{
    static queue_t queues[2];
    static unsigned used;
    assert(used < 2 && capacity <= 2 && size <= 64);
    queues[used] = (queue_t){.capacity = capacity, .size = size};
    return &queues[used++];
}
static void xQueueReset(QueueHandle_t q) { q->count = 0; }
static void xQueueOverwrite(QueueHandle_t q, const void *item)
{
    assert(q->capacity == 1);
    memcpy(q->items[0], item, q->size);
    q->count = 1;
}
static int xQueueSend(QueueHandle_t q, const void *item, unsigned wait)
{
    assert(!wait);
    if (q->count == q->capacity) return 0;
    memcpy(q->items[q->count++], item, q->size);
    return pdTRUE;
}
static int xQueueReceive(QueueHandle_t q, void *item, unsigned wait)
{
    if (!q->count) { ticks += wait; return 0; }
    memcpy(item, q->items[0], q->size);
    if (--q->count) memcpy(q->items[0], q->items[1], q->size);
    return pdTRUE;
}
static struct { uint16_t conn_id, write_char_handle; } s_ble_profile = {1, 2};
static int ble_write_with_response(uint16_t conn, uint16_t handle, const uint8_t *data, size_t length);
static int ble_write_without_response(uint16_t conn, uint16_t handle, const uint8_t *data, size_t length);
#include "../components/dji_camera_sdk/data/data.c"
#include "../components/dji_camera_sdk/logic/command_logic.c"

connect_state_t connect_logic_get_state(void) { return PROTOCOL_CONNECTED; }

static unsigned statuses, modes, writes;
static bool fail_write, silent, disconnected;
static void status_cb(void *data)
{
    assert(((camera_status_push_command_frame *)data)->camera_bat_percentage == 87);
    statuses++;
}
static void mode_cb(void *data)
{
    assert(((new_camera_status_push_command_frame *)data)->type_mode_param == 2);
    modes++;
}

static void notify(uint8_t set, uint8_t id, bool reply, uint8_t seq, size_t payload)
{
    uint8_t packet[96] = {0xaa, (uint8_t)(payload + 18), 0, reply ? 0x20 : 0};
    packet[8] = seq;
    uint16_t header = calculate_crc16(packet, 10);
    memcpy(packet + 10, &header, 2);
    packet[12] = set; packet[13] = id;
    if (id == 2) packet[14 + 37] = 87;
    if (id == 6) packet[14 + 23] = 2;
    if (id == 0x19 && !reply) packet[14 + 26] = 2;
    uint32_t crc = calculate_crc32(packet, 14 + payload);
    memcpy(packet + 14 + payload, &crc, 4);
    receive_camera_notify_handler(packet, packet[1]);
}

static int ble_write_with_response(uint16_t conn, uint16_t handle, const uint8_t *data, size_t length)
{
    assert(conn == 1 && handle == 2 && length == data[1]);
    ++writes;
    if (disconnected) { data_disconnected(); return ESP_OK; }
    if (fail_write) return ESP_ERR_INVALID_STATE;
    if (silent) return ESP_OK;
    if (data[13] == 0x19) {
        notify(0, 0x19, false, data[8], 32); /* Short approval and ACK with valid CRCs. */
        notify(0, 0x19, true, data[8], 8);
        notify(0, 0x19, false, data[8], 33); /* Approval before ACK, same sequence. */
        notify(0, 0x19, true, data[8], 9);
    } else if (data[13] == 3) {
        const uint8_t start[] = {0xaa,0x1b,0,1,0,0,0,0,1,0,0x55,0x2e,0x1d,3,0,0,0xff,0x33,0,0,0,0,0,0x27,0x3e,0xc9,0xa3};
        const uint8_t stop[] = {0xaa,0x1b,0,1,0,0,0,0,2,0,0x55,0xde,0x1d,3,0,0,0xff,0x33,1,0,0,0,0,0xfa,0x93,0x59,0xcb};
        assert(length == sizeof(start) && !memcmp(data, writes == 1 ? start : stop, length));
        notify(0x1d, 2, false, data[8], 38);
        notify(0, 0, true, data[8], 21); /* Same sequence, wrong command. */
        notify(0x1d, 3, true, 90, 1);
        notify(0x1d, 3, true, 91, 1);
        notify(0x1d, 3, true, data[8], 1);
    } else {
        assert(length == 18 && !data[12] && !data[13]);
        notify(0, 0, true, 90, 18); /* Delayed reply to an earlier request. */
        notify(0, 0, true, data[8], 24);
    }
    return ESP_OK;
}
static int ble_write_without_response(uint16_t conn, uint16_t handle, const uint8_t *data, size_t length)
{
    assert(conn == 1 && handle == 2 && length == 24);
    assert(!memcmp(data + 12, (uint8_t[]){0x1d,5,3,20,0,0,0,0}, 8));
    return fail_write ? ESP_ERR_INVALID_STATE : ESP_OK;
}

int main(void)
{
    notify(0x1d, 2, false, 1, 38); /* Inactive adapter. */
    assert(data_init() == ESP_OK);
    data_register_status_update_callback(status_cb);
    data_register_new_status_update_callback(mode_cb);
    assert(sizeof(camera_status_push_command_frame) == 38 && sizeof(new_camera_status_push_command_frame) == 46);
    notify(0x1d, 2, false, 1, 37);
    notify(0x1d, 2, true, 1, 38);
    notify(0x1d, 6, false, 1, 45);
    assert(!statuses && !modes);
    notify(0x1d, 6, false, 1, 46);
    assert(modes == 1);
    assert(command_logic_set_recording(true) == 0);
    assert(command_logic_set_recording(false) == 0 && statuses == 2);
    assert(command_logic_check_version());
    assert(subscript_camera_status(3, 20) == 0);
    connection_request_command_frame request = {.device_id = 0x12345678};
    CommandResult ack = send_command(0, 0x19, CMD_WAIT_RESULT, &request, 33, 1000);
    assert(ack.error == ESP_OK && ack.reply.connection.ret_code == 0);
    connection_request_command_frame approval;
    uint16_t seq;
    assert(data_wait_approval(1000, &seq, &approval) == ESP_OK);
    assert(seq == 33 && approval.verify_mode == 2);
    assert(data_wait_approval(1000, &seq, &approval) == ESP_ERR_TIMEOUT);
    silent = true;
    assert(command_logic_set_recording(true) == -2 && ticks == 6000 && writes == 5);
    fail_write = true;
    assert(command_logic_set_recording(false) == -2 && ticks == 6000 && writes == 6);
    assert(subscript_camera_status(3, 20) != 0);
    disconnected = true;
    assert(!command_logic_check_version() && ticks == 6000);
    assert(data_wait_approval(30000, &seq, &approval) == ESP_ERR_INVALID_STATE);
    assert(ticks == 6000);
    uint8_t frame[DJI_TX_MAX];
    assert(!protocol_create_frame(0x1d, 3, 1, NULL, 0, frame));
    assert(!protocol_create_frame(0x1d, 0xff, 1, &request, 0, frame));
    size_t length = protocol_create_frame(0, 0x19, 2, &request, 0xff01, frame);
    protocol_frame_t parsed;
    assert(length == 51 && protocol_parse_notification(frame, length, &parsed) && parsed.seq == 0xff01);
    for (size_t i = 0; i < length; ++i) {
        assert(!protocol_parse_notification(frame, i, &parsed));
        frame[i] ^= 1;
        assert(!protocol_parse_notification(frame, length, &parsed));
        frame[i] ^= 1;
    }
    puts("DJI R SDK wire bytes, CRC, status routing, approval, delayed ACK and failure checks passed.");
}
