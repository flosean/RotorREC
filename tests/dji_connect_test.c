#include <assert.h>
#include <stdio.h>
#define RR_CONNECT_HOST_TEST
#include "../components/dji_camera_sdk/logic/connect_logic.c"

test_ble_profile_t s_ble_profile;
static bool missing_ack, rejected, truncated, ack_rejected, ack_truncated;
static unsigned waits, replies, scans, disconnects;
static bool request_failed, ack_failed, drop_after_notify;
static unsigned delays, elapsed, link_at, handles_at, lost_at, cancellations;
static bool pending;
void data_disconnected(void) {}
void receive_camera_notify_handler(const uint8_t *data, size_t length) { (void)data; (void)length; }
void ble_set_notify_callback(void (*callback)(const uint8_t *, size_t)) { (void)callback; }
void ble_set_state_callback(void (*callback)(void)) { (void)callback; }
int ble_init(void) { return 0; }
int ble_start_scanning_and_connect(bool reconnect) { (void)reconnect; ++scans; return 0; }
bool ble_connect_attempt_finished(void) { return !pending; }
int ble_cancel_pending_connect(void) { ++cancellations; return 0; }
int ble_disconnect(void) { ++disconnects; s_ble_profile.connection_status.is_connected = false; receive_camera_disconnect_handler(); return 0; }
int ble_register_notify(uint16_t connection, uint16_t handle) {
    (void)connection; (void)handle;
    if (drop_after_notify) ble_disconnect();
    return 0;
}
void vTaskDelay(unsigned ticks)
{
    ++delays;
    if (!pending) return;
    assert(ticks > 0);
    elapsed += ticks;
    s_ble_profile.connection_status.is_connected = elapsed >= link_at && elapsed < lost_at;
    s_ble_profile.handle_discovery.notify_char_handle_found = elapsed >= link_at;
    s_ble_profile.handle_discovery.write_char_handle_found = elapsed >= handles_at;
}
static int timed_connect(unsigned link, unsigned handles, unsigned lost)
{
    pending = true;
    elapsed = delays = cancellations = disconnects = 0;
    link_at = link;
    handles_at = handles;
    lost_at = lost;
    s_ble_profile = (test_ble_profile_t){0};
    int result = connect_logic_ble_connect(true);
    pending = false;
    return result;
}
uint16_t generate_seq(void) { return 1; }
CommandResult send_command(uint8_t set, uint8_t id, uint8_t type,
    const void *frame, uint16_t seq, int timeout)
{
    (void)frame; (void)seq; (void)timeout;
    assert(set == 0 && id == 0x19);
    if (type == ACK_NO_RESPONSE) { ++replies; return (CommandResult){.error = ack_failed ? -1 : 0}; }
    if (request_failed) return (CommandResult){.error = -1};
    if (missing_ack) return (CommandResult){.error = ESP_ERR_TIMEOUT};
    if (ack_truncated) return (CommandResult){.error = -1};
    return (CommandResult){.reply.connection.ret_code = ack_rejected ? 1 : 0};
}
int data_wait_approval(int timeout_ms, uint16_t *seq, connection_request_command_frame *approval)
{
    assert(timeout_ms == 30000);
    ++waits;
    *approval = (connection_request_command_frame){.verify_mode = 2, .verify_data = rejected ? 1 : 0};
    *seq = 2;
    return truncated ? -1 : ESP_OK;
}
int main(void)
{
    int8_t mac[6] = {0};
    for (unsigned scenario = 0; scenario < 8; ++scenario) {
        missing_ack = scenario == 1; rejected = scenario == 2; truncated = scenario == 3;
        ack_rejected = scenario == 4; ack_truncated = scenario == 5;
        request_failed = scenario == 6; ack_failed = scenario == 7;
        waits = replies = disconnects = 0; connect_state = BLE_CONNECTED;
        s_ble_profile.connection_status.is_connected = true;
        int result = connect_logic_protocol_connect(1, sizeof(mac), mac, 0, 1, 1234, 0);
        assert(waits == (scenario < 4 || ack_failed ? 1U : 0U)); /* Approval without a request ACK is consumed once. */
        if (scenario < 2) assert(result == 0 && replies == 1 && connect_state == PROTOCOL_CONNECTED);
        else assert(result == ((rejected || ack_rejected) ? CONNECT_PROTOCOL_REJECTED : -1) &&
                    replies == (ack_failed ? 1U : 0U) && disconnects == 1);
    }
    connect_state = PROTOCOL_CONNECTED;
    receive_camera_disconnect_handler();
    assert(connect_state == BLE_INIT_COMPLETE && scans == 0);
    s_ble_profile.connection_status.is_connected = false;
    assert(connect_logic_ble_disconnect() == 0 && connect_state == BLE_INIT_COMPLETE);
    assert(connect_logic_protocol_connect(1, 6, mac, 0, 1, 1234, 0) == -1);
    assert(connect_logic_ble_connect(false) == -1 && scans == 1 && delays == 0);
    s_ble_profile.handle_discovery.notify_char_handle_found = true;
    s_ble_profile.handle_discovery.write_char_handle_found = true;
    s_ble_profile.connection_status.is_connected = true;
    drop_after_notify = true;
    assert(connect_logic_ble_connect(true) == -1 && connect_state == BLE_INIT_COMPLETE);
    s_ble_profile.connection_status.is_connected = true;
    drop_after_notify = false;
    assert(connect_logic_ble_connect(false) == 0 && connect_state == BLE_CONNECTED && delays == 0);
    assert(timed_connect(45, 117, UINT32_MAX) == 0 && elapsed == 120);
    assert(timed_connect(701, 1341, UINT32_MAX) == 0 && elapsed == 1400);
    assert(timed_connect(45, 117, 95) == -1 && elapsed == 100 && connect_state == BLE_INIT_COMPLETE);
    assert(timed_connect(UINT32_MAX, UINT32_MAX, UINT32_MAX) == -1 &&
           elapsed == 30000 && cancellations == 1 && disconnects == 0 && delays == 320);
    assert(timed_connect(45, UINT32_MAX, UINT32_MAX) == -1 &&
           elapsed == 30060 && cancellations == 0 && disconnects == 1);
    puts("DJI handshake ACK/approval ordering, rejection, truncation and nonblocking disconnect passed.");
    return 0;
}
