/*
 * main.c - Application entry point for mecanum robot motion controller
 *
 * Initializes all subsystems and creates FreeRTOS tasks.
 * ESP32-C3 / ESP-IDF v6.0
 */

#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "ble_server.h"
#include "stepper_control.h"
#include "tmc2209_uart.h"
#include "tmc2209_diagnostics.h"
#include "kinematics.h"
#include "accel_ramp.h"
#include "battery_monitor.h"

static const char *TAG = "MAIN";

/* Motor control task parameters.
 * Priority MUST be above NimBLE host task (21) on single-core ESP32-C3,
 * otherwise NimBLE starves the motor task and speeds get stuck.
 * The motor task yields every 10 ms via xQueueReceive, so NimBLE still
 * gets sufficient CPU time between motor updates. */
#define MOTOR_TASK_STACK_SIZE  4096
#define MOTOR_TASK_PRIORITY    22

/* Joystick data queue - depth 1 (overwrite mode, always latest data) */
static QueueHandle_t joystick_queue = NULL;

/* --------------------------------------------------------------------------
 * Set default log levels for all modules at startup
 * -------------------------------------------------------------------------- */
static void set_default_log_levels(void)
{
#ifdef CONFIG_MOTION_DEBUG_STARTUP_LEVEL
    esp_log_level_t level = (esp_log_level_t)CONFIG_MOTION_DEBUG_STARTUP_LEVEL;
#else
    esp_log_level_t level = ESP_LOG_INFO;
#endif

    esp_log_level_set("MAIN",      level);
    esp_log_level_set("BLE",       level);
    esp_log_level_set("BLE_DATA",  (level >= ESP_LOG_INFO) ? ESP_LOG_WARN : level);
    esp_log_level_set("STEPPER",   level);
    esp_log_level_set("TMC",       level);
    esp_log_level_set("TMC_DIAG",  level);
    esp_log_level_set("KINEM",     (level >= ESP_LOG_INFO) ? ESP_LOG_WARN : level);
    esp_log_level_set("ACCEL",     (level >= ESP_LOG_INFO) ? ESP_LOG_WARN : level);
}

/* --------------------------------------------------------------------------
 * Motor control task
 *
 * Receives joystick data from BLE, computes kinematics, updates stepper
 * speeds through the acceleration ramp module.
 *
 * Safety layers (each independent):
 * 1. This task polls ble_server_is_connected() every 10 ms — if the link
 *    drops, motors are immediately ramped to zero.
 * 2. If no joystick data arrives for MOTOR_SAFETY_TIMEOUT_MS (even while
 *    connected), motors are ramped to zero.  The BLE app sends every
 *    ~100 ms, so 2 s gives 20× headroom.
 * 3. The ISR-level watchdog (stepper_feed_watchdog) is only reset when
 *    new joystick data actually arrives.  If it isn't fed for 500 ms
 *    the ISR itself force-zeros all motor speeds at hardware level.
 * -------------------------------------------------------------------------- */
#define MOTOR_SAFETY_TIMEOUT_MS  2000

/* Publishes pack voltage and per-driver status over BLE. Kept at a low
 * priority: a late telemetry frame is harmless, a late step pulse is not. */
static void telemetry_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "Telemetry task started (every %d ms)", CONFIG_MOTION_TELEMETRY_PERIOD_MS);
    for (;;) {
        ble_server_publish_telemetry();
        vTaskDelay(pdMS_TO_TICKS(CONFIG_MOTION_TELEMETRY_PERIOD_MS));
    }
}

static void motor_control_task(void *arg)
{
    ESP_LOGI(TAG, "Motor control task started (prio=%d)", MOTOR_TASK_PRIORITY);

    joystick_data_t data;
    int32_t wheel_speeds[NUM_STEPPERS];
    int32_t zero_speeds[NUM_STEPPERS];
    memset(zero_speeds, 0, sizeof(zero_speeds));

    /* Update rate for acceleration ramp: 100 Hz = 10 ms period */
    const TickType_t update_period = pdMS_TO_TICKS(10);

    /* Track time since last joystick data for safety timeout */
    TickType_t last_data_tick = xTaskGetTickCount();
    bool motors_stopped = true;  /* Start in stopped state */
    uint32_t heartbeat_counter = 0;

    while (1) {
        /* --- 1. Check BLE connection (every loop = every 10 ms) --- */
        if (!motors_stopped && !ble_server_is_connected()) {
            ESP_LOGW(TAG, "BLE disconnected — stopping motors");
            accel_ramp_set_target(zero_speeds);
            motors_stopped = true;
        }

        /* --- 2. Process joystick data from queue --- */
        if (xQueueReceive(joystick_queue, &data, update_period) == pdTRUE) {
            last_data_tick = xTaskGetTickCount();

            /* Feed the ISR-level watchdog (only here, NOT in set_speeds) */
            stepper_feed_watchdog();

            /* Compute kinematics and set ramp target */
            kinematics_compute(&data, wheel_speeds);
            accel_ramp_set_target(wheel_speeds);
            motors_stopped = false;
        }

        /* --- 3. Data timeout (works regardless of connection state) --- */
        if (!motors_stopped) {
            TickType_t elapsed = xTaskGetTickCount() - last_data_tick;
            if (elapsed >= pdMS_TO_TICKS(MOTOR_SAFETY_TIMEOUT_MS)) {
                ESP_LOGW(TAG, "Safety timeout: no joystick data for %d ms, stopping motors",
                         MOTOR_SAFETY_TIMEOUT_MS);
                accel_ramp_set_target(zero_speeds);
                motors_stopped = true;
            }
        }

        /* --- 4. Update the acceleration ramp --- */
        accel_ramp_update();

        /* Periodic heartbeat (every ~5 s) for diagnostics */
        if (++heartbeat_counter >= 500) {
            heartbeat_counter = 0;
            ESP_LOGI(TAG, "motor_ctrl alive | connected=%d stopped=%d",
                     ble_server_is_connected(), motors_stopped);
        }
    }
}

/* --------------------------------------------------------------------------
 * app_main - initialization sequence
 * -------------------------------------------------------------------------- */
void app_main(void)
{
    ESP_LOGI(TAG, "=== Motion Controller System ===");
    ESP_LOGI(TAG, "ESP-IDF v%s on %s", esp_get_idf_version(), CONFIG_IDF_TARGET);

    /* Set default log levels */
    set_default_log_levels();

    /* 1. Initialize NVS (required by NimBLE) */
    ESP_LOGI(TAG, "Step 1: Initializing NVS flash");
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS flash needs erase");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* 2. Initialize UART for TMC2209 */
    ESP_LOGI(TAG, "Step 2: Initializing TMC2209 UART");
    ESP_ERROR_CHECK(tmc2209_uart_init());

    /* 3. Initialize stepper GPIO + gptimer (this also configures GPIO pins) */
    ESP_LOGI(TAG, "Step 3: Initializing stepper control (GPIO + gptimer)");
    ESP_ERROR_CHECK(stepper_control_init());

    /* 4. Initialize TMC2209 drivers */
    ESP_LOGI(TAG, "Step 4: Initializing TMC2209 drivers");
    ESP_ERROR_CHECK(tmc2209_init_drivers());

    /* 5. Initialize acceleration ramp module */
    ESP_LOGI(TAG, "Step 5: Initializing acceleration ramp");
    accel_ramp_init();

    /* 6. Create joystick data queue */
    ESP_LOGI(TAG, "Step 6: Creating joystick data queue");
    joystick_queue = xQueueCreate(1, sizeof(joystick_data_t));
    if (joystick_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create joystick queue!");
        return;
    }

    /* 7. Initialize BLE (NimBLE) */
    ESP_LOGI(TAG, "Step 7: Initializing BLE server");
    ESP_ERROR_CHECK(ble_server_init(joystick_queue));

    /* 8. Create Motor Control task */
    ESP_LOGI(TAG, "Step 8: Creating motor control task");
    BaseType_t task_ret = xTaskCreate(motor_control_task,
                                       "motor_ctrl",
                                       MOTOR_TASK_STACK_SIZE,
                                       NULL,
                                       MOTOR_TASK_PRIORITY,
                                       NULL);
    if (task_ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create motor control task!");
        return;
    }

    /* 9. Create TMC diagnostics task */
    ESP_LOGI(TAG, "Step 9: Starting TMC diagnostics task");
    ESP_ERROR_CHECK(tmc2209_diagnostics_start());

    /* 10. Telemetry */
    ESP_LOGI(TAG, "Step 10: Starting telemetry task");
    /* Not an error when the battery monitor is compiled out or has no divider:
     * the frame simply omits the voltage and still carries driver status. */
    (void)battery_monitor_init();
    xTaskCreate(telemetry_task, "telemetry", 3072, NULL, 2, NULL);

    /* Initialization complete */
    ESP_LOGI(TAG, "=== Initialization complete ===");
    ESP_LOGI(TAG, "Kinematic model: %s",
#ifdef CONFIG_MOTION_KINEMATIC_CUSTOM
             "Custom (temp.ino)"
#else
             "Standard Mecanum"
#endif
    );
    ESP_LOGI(TAG, "Acceleration ramp: %s",
#ifdef CONFIG_MOTION_ACCEL_RAMP_ENABLE
             "Enabled"
#else
             "Disabled"
#endif
    );

    /* app_main task is done - it can return (FreeRTOS will idle it) */
}
