/*
 * kinematics.h - Kinematic models for mecanum robot
 *
 * Supports compile-time switching between the custom (temp.ino) model
 * and standard Mecanum inverse kinematics via Kconfig.
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Joystick input data from BLE.
 */
typedef struct {
    float speed;     /**< 0..100 percentage */
    float angle;     /**< -180..+180 degrees */
    float rotation;  /**< -100..+100 percentage */
} joystick_data_t;

/**
 * @brief Compute wheel speeds from joystick input.
 *
 * Uses the kinematic model selected via Kconfig.
 * Applies the hardware rotation matrix.
 *
 * @param input   Joystick data (speed, angle, rotation).
 * @param speeds  Output array of 4 wheel speeds in microsteps/s.
 */
void kinematics_compute(const joystick_data_t *input, int32_t speeds[4]);

#ifdef __cplusplus
}
#endif
