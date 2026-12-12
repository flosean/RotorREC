#pragma once
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
typedef int esp_err_t;
#define ESP_OK 0
#include "command_logic.h"
typedef uint32_t TickType_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m) ((void)(m))
#define pdMS_TO_TICKS(ms) (ms)
#define ESP_MAC_BT 0
#define ESP_ERROR_CHECK(result) assert((result) == 0)
#include "connect_logic.h"
TickType_t xTaskGetTickCount(void);
void vTaskDelay(TickType_t ticks);
int esp_read_mac(uint8_t *mac, int kind);
esp_err_t data_init(void);
void data_register_status_update_callback(void (*callback)(void *));
void data_register_new_status_update_callback(void (*callback)(void *));
