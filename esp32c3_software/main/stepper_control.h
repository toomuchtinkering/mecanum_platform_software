/*
 * stepper_control.h - Hardware timer-driven stepper motor control
 *
 * Uses ESP-IDF gptimer with phase accumulator / Bresenham approach
 * to generate step pulses for 4 stepper motors from a single timer ISR.
 */

#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NUM_STEPPERS        4
#define MICROSTEPPING       16
#define MAX_MOTOR_SPEED     1000        /* steps/s */
#define MAX_MICROSTEP_SPEED (MAX_MOTOR_SPEED * MICROSTEPPING)  /* 16000 µsteps/s */

/* Timer base frequency (Hz). ~200 kHz = 5 µs period */
#define STEPPER_TIMER_FREQ_HZ   200000

/**
 * @brief Initialize GPIO pins and gptimer for step pulse generation.
 * @return ESP_OK on success.
 */
esp_err_t stepper_control_init(void);

/**
 * @brief Set target speeds for all 4 steppers (in microsteps/s).
 *        Positive = forward, negative = reverse.
 *        Lock-free: each int32_t store is atomic on 32-bit RISC-V, and
 *        taking a spinlock here would disable the 200 kHz step ISR.
 *
 * @param speeds Array of NUM_STEPPERS int32_t speed values.
 */
void stepper_set_speeds(const int32_t speeds[NUM_STEPPERS]);

/**
 * @brief Reset the ISR-level speed watchdog.
 *
 *        Call this when fresh joystick data is received. If not called
 *        within ~500 ms, the ISR will force-zero all motor speeds as a
 *        hardware-level safety mechanism.
 */
void stepper_feed_watchdog(void);

#ifdef __cplusplus
}
#endif
