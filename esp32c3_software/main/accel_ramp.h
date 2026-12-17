/*
 * accel_ramp.h - Linear acceleration ramp module
 *
 * Smoothly interpolates stepper speeds from current to target values
 * to reduce mechanical jitter and prevent missed steps.
 */

#pragma once

#include <stdint.h>
#include "stepper_control.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the acceleration ramp module.
 */
void accel_ramp_init(void);

/**
 * @brief Set new target speeds for all steppers.
 *
 * @param target_speeds Array of NUM_STEPPERS target speeds in microsteps/s.
 */
void accel_ramp_set_target(const int32_t target_speeds[NUM_STEPPERS]);

/**
 * @brief Update one ramp step. Call this from the motor control task, nominally
 *        at ~100 Hz; the increment is derived from the time actually elapsed,
 *        so an irregular call rate does not change the acceleration.
 *        Computes the next interpolated speed and writes it to stepper_set_speeds().
 */
void accel_ramp_update(void);

#ifdef __cplusplus
}
#endif
