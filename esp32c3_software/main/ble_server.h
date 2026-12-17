/*
 * ble_server.h - NimBLE GATT server for motion controller
 *
 * Provides a BLE service with a write-only characteristic
 * for receiving joystick data from the controller app.
 */

#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "kinematics.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the NimBLE stack and register GATT services.
 *
 * @param joystick_queue Queue handle to send joystick_data_t items to.
 * @return ESP_OK on success.
 */
esp_err_t ble_server_init(QueueHandle_t joystick_queue);

/**
 * @brief Start BLE advertising.
 */
void ble_server_start_advertising(void);

/**
 * @brief Build and publish a telemetry frame.
 *
 * Gathers the pack voltage (when a battery monitor is fitted) and the latest
 * per-driver state, formats the frame defined in docs/ble-protocol.md, and
 * notifies it when a client has subscribed. Cheap to call when nobody is
 * listening: the frame is still refreshed so a plain read returns fresh data.
 */
void ble_server_publish_telemetry(void);

/**
 * @brief Check if a BLE client is currently connected.
 *
 * @return true if connected, false otherwise.
 */
bool ble_server_is_connected(void);

#ifdef __cplusplus
}
#endif
