/*
 * accel_ramp.c - Linear acceleration ramp module
 *
 * Smoothly interpolates stepper speeds from current to target values.
 * Call accel_ramp_update() from the motor control task; the ramp measures
 * its own elapsed time, so the call rate does not have to be exact.
 */

#include "accel_ramp.h"
#include "stepper_control.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdlib.h>

static const char *TAG = "ACCEL";

#ifdef CONFIG_MOTION_ACCEL_RAMP_ENABLE
/* Longest interval the ramp will integrate in a single call.  The motor task
 * shares one core with the NimBLE host task (prio 21) and can be starved for
 * a while during BLE activity; without this cap the first call afterwards
 * would apply the whole missed interval at once, which is exactly the abrupt
 * speed change the ramp exists to prevent. */
#define ACCEL_MAX_ELAPSED_MS   50

/* Log the ramp state at ~2 Hz rather than on every update.  At DEBUG this
 * function is called ~100x/s; one line per motor per call would be ~400
 * lines/s, which does not fit through a 115200 baud console and would block
 * the motor task inside ESP_LOG. */
#define ACCEL_LOG_INTERVAL     50
#endif

static int32_t target_speeds[NUM_STEPPERS];
static int32_t current_speeds[NUM_STEPPERS];

#ifdef CONFIG_MOTION_ACCEL_RAMP_ENABLE
static TickType_t last_update_tick;
static uint32_t   log_counter;
#endif

void accel_ramp_init(void)
{
    for (int i = 0; i < NUM_STEPPERS; i++) {
        target_speeds[i] = 0;
        current_speeds[i] = 0;
    }

#ifdef CONFIG_MOTION_ACCEL_RAMP_ENABLE
    last_update_tick = xTaskGetTickCount();
    log_counter = 0;
    ESP_LOGI(TAG, "Acceleration ramp enabled: rate=%d µsteps/s² (time-based, cap %d ms per update)",
             CONFIG_MOTION_ACCEL_RATE, ACCEL_MAX_ELAPSED_MS);
#else
    ESP_LOGI(TAG, "Acceleration ramp disabled (instant speed changes)");
#endif
}

void accel_ramp_set_target(const int32_t new_targets[NUM_STEPPERS])
{
    for (int i = 0; i < NUM_STEPPERS; i++) {
        target_speeds[i] = new_targets[i];
    }
}

void accel_ramp_update(void)
{
#ifdef CONFIG_MOTION_ACCEL_RAMP_ENABLE
    /* Derive the speed increment from the time actually elapsed.  The motor
     * task's loop is not a fixed 100 Hz: xQueueReceive() returns early
     * whenever joystick data arrives, so a fixed increment per update would
     * make the acceleration depend on how fast the app sends. */
    TickType_t now = xTaskGetTickCount();
    uint32_t elapsed_ms = (uint32_t)(now - last_update_tick) * portTICK_PERIOD_MS;
    last_update_tick = now;

    if (elapsed_ms > ACCEL_MAX_ELAPSED_MS) {
        elapsed_ms = ACCEL_MAX_ELAPSED_MS;
    }

    int32_t step = (int32_t)(((uint64_t)CONFIG_MOTION_ACCEL_RATE * elapsed_ms) / 1000U);

    for (int i = 0; i < NUM_STEPPERS; i++) {
        int32_t diff = target_speeds[i] - current_speeds[i];

        if (diff == 0) {
            continue;
        }

        if (abs(diff) <= step) {
            /* Close enough - snap to target */
            current_speeds[i] = target_speeds[i];
        } else if (diff > 0) {
            current_speeds[i] += step;
        } else {
            current_speeds[i] -= step;
        }
    }

    if (++log_counter >= ACCEL_LOG_INTERVAL) {
        log_counter = 0;
        ESP_LOGD(TAG, "cur=[%"PRId32" %"PRId32" %"PRId32" %"PRId32"] "
                 "tgt=[%"PRId32" %"PRId32" %"PRId32" %"PRId32"] step=%"PRId32"/%"PRIu32"ms",
                 current_speeds[0], current_speeds[1], current_speeds[2], current_speeds[3],
                 target_speeds[0], target_speeds[1], target_speeds[2], target_speeds[3],
                 step, elapsed_ms);
    }

    stepper_set_speeds(current_speeds);
#else
    /* No ramp - instant speed changes */
    for (int i = 0; i < NUM_STEPPERS; i++) {
        current_speeds[i] = target_speeds[i];
    }
    stepper_set_speeds(current_speeds);
#endif
}
