#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include "command_logic.h"
#include "connect_logic.h"
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_TIMEOUT 1
void data_disconnected(void);
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define pdMS_TO_TICKS(ms) (ms)
typedef struct {
    struct { bool is_connected; } connection_status;
    struct { bool notify_char_handle_found, write_char_handle_found; } handle_discovery;
    uint16_t conn_id, notify_char_handle;
} test_ble_profile_t;
extern test_ble_profile_t s_ble_profile;
void receive_camera_notify_handler(const uint8_t *data, size_t length);
void ble_set_notify_callback(void (*callback)(const uint8_t *, size_t));
void ble_set_state_callback(void (*callback)(void));
int ble_init(void);
int ble_start_scanning_and_connect(bool reconnect);
bool ble_connect_attempt_finished(void);
int ble_cancel_pending_connect(void);
int ble_disconnect(void);
int ble_register_notify(uint16_t connection, uint16_t handle);
void vTaskDelay(unsigned ticks);
int data_wait_approval(int timeout_ms, uint16_t *seq, connection_request_command_frame *approval);
