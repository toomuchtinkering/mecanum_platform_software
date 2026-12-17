/*
 * kinematics.c - Kinematic models for mecanum robot
 *
 * Supports compile-time switching between the custom (temp.ino) model
 * and standard Mecanum inverse kinematics via Kconfig.
 */

#include "kinematics.h"
#include "stepper_control.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include <math.h>

static const char *TAG = "KINEM";

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Hardware rotation matrix: accounts for physical motor mounting orientations */
static const float hardware_rotation_matrix[NUM_STEPPERS] = {-1.0f, 1.0f, 1.0f, -1.0f};

/**
 * Scale all four wheel speeds down proportionally if any of them exceeds
 * MAX_MICROSTEP_SPEED.
 *
 * Scaling rather than clamping is deliberate: clamping a single wheel would
 * skew the resulting motion vector, so the robot would drive somewhere other
 * than commanded.  Scaling keeps the direction and only reduces the speed.
 *
 * The custom model is already bounded by construction, so this is a no-op
 * there.  The Mecanum model is not: it sums vy + vx + rotation, each of which
 * can reach MAX_MICROSTEP_SPEED on its own, so a diagonal-plus-spin command
 * could ask for 3x the maximum -- past what the motors can follow, and close
 * to the STEPPER_TIMER_FREQ_HZ ceiling at which the phase accumulator
 * saturates to one step per ISR tick.
 */
static void limit_wheel_speeds(float speeds[NUM_STEPPERS])
{
    float peak = 0.0f;

    for (int i = 0; i < NUM_STEPPERS; i++) {
        float magnitude = fabsf(speeds[i]);
        if (magnitude > peak) {
            peak = magnitude;
        }
    }

    if (peak > (float)MAX_MICROSTEP_SPEED) {
        float scale = (float)MAX_MICROSTEP_SPEED / peak;
        for (int i = 0; i < NUM_STEPPERS; i++) {
            speeds[i] *= scale;
        }
    }
}

#if defined(CONFIG_MOTION_KINEMATIC_CUSTOM)

/**
 * Custom kinematics model - exact reproduction of temp.ino set_stepper_speeds()
 */
void kinematics_compute(const joystick_data_t *input, int32_t speeds[4])
{
    /* Convert joystick input to internal state (matching update_state()) */
    float speed = input->speed / 100.0f * MAX_MICROSTEP_SPEED;
    float rotation = input->rotation / 100.0f;  /* -1.0 to 1.0 */

    /* The protocol angle is right-handed: 0 forward, +90 left, -90 right.
     * The quadrant mapping below counts the other way round, +90 right, so the
     * angle is negated here. */
    float direction = -input->angle;

    float direction_cosine = cosf((float)(M_PI / 180.0 * 2.0 * direction));
    float stepper_speeds[NUM_STEPPERS];

    /* Quadrant-based direction mapping */
    if (direction <= 90.0f && direction >= 0.0f) {
        stepper_speeds[0] = speed * direction_cosine;
        stepper_speeds[1] = speed;
        stepper_speeds[2] = speed * direction_cosine;
        stepper_speeds[3] = speed;
    } else if (direction <= 180.0f && direction > 90.0f) {
        stepper_speeds[0] = -1.0f * speed;
        stepper_speeds[1] = -1.0f * speed * direction_cosine;
        stepper_speeds[2] = -1.0f * speed;
        stepper_speeds[3] = -1.0f * speed * direction_cosine;
    } else if (direction <= 0.0f && direction >= -90.0f) {
        stepper_speeds[0] = speed;
        stepper_speeds[1] = speed * direction_cosine;
        stepper_speeds[2] = speed;
        stepper_speeds[3] = speed * direction_cosine;
    } else if (direction < -90.0f && direction >= -180.0f) {
        stepper_speeds[0] = -1.0f * speed * direction_cosine;
        stepper_speeds[1] = -1.0f * speed;
        stepper_speeds[2] = -1.0f * speed * direction_cosine;
        stepper_speeds[3] = -1.0f * speed;
    } else {
        /* Edge case - zero all */
        for (int i = 0; i < NUM_STEPPERS; i++) {
            stepper_speeds[i] = 0.0f;
        }
    }

    /* Apply rotation (matching temp.ino) */
    float abs_rotation = fabsf(rotation);
    stepper_speeds[0] = stepper_speeds[0] * (1.0f - abs_rotation)
                       + MAX_MICROSTEP_SPEED * rotation * 1.0f;
    stepper_speeds[1] = stepper_speeds[1] * (1.0f - abs_rotation)
                       + MAX_MICROSTEP_SPEED * rotation * -1.0f;
    stepper_speeds[2] = stepper_speeds[2] * (1.0f - abs_rotation)
                       + MAX_MICROSTEP_SPEED * rotation * -1.0f;
    stepper_speeds[3] = stepper_speeds[3] * (1.0f - abs_rotation)
                       + MAX_MICROSTEP_SPEED * rotation * 1.0f;

    /* Keep the commanded speeds inside what the hardware can actually do */
    limit_wheel_speeds(stepper_speeds);

    /* Apply hardware rotation matrix and convert to int32_t */
    for (int i = 0; i < NUM_STEPPERS; i++) {
        stepper_speeds[i] *= hardware_rotation_matrix[i];
        speeds[i] = (int32_t)stepper_speeds[i];
    }

    ESP_LOGD(TAG, "Custom: dir=%.1f spd=%.1f rot=%.2f -> FL=%"PRId32" FR=%"PRId32
             " RL=%"PRId32" RR=%"PRId32,
             direction, speed, rotation, speeds[1], speeds[0], speeds[2], speeds[3]);
}

#elif defined(CONFIG_MOTION_KINEMATIC_MECANUM)

/**
 * Standard Mecanum inverse kinematics model.
 *
 * Stepper 0 = FR, Stepper 1 = FL, Stepper 2 = RL, Stepper 3 = RR
 *
 * Angles are right-handed, as specified in docs/ble-protocol.md:
 *   forward = speed * cos(direction)    // 0 degrees
 *   right   = -speed * sin(direction)   // +90 degrees is left, so right is -sin
 *
 * Positive rotation is anticlockwise seen from above (docs/ble-protocol.md),
 * which drives the right-hand wheels forward and the left-hand ones back:
 *
 * FL = forward + right - rotation * max_speed
 * FR = forward - right + rotation * max_speed
 * RL = forward - right - rotation * max_speed
 * RR = forward + right + rotation * max_speed
 */
void kinematics_compute(const joystick_data_t *input, int32_t speeds[4])
{
    float speed = input->speed / 100.0f * MAX_MICROSTEP_SPEED;
    float direction_rad = input->angle * (float)(M_PI / 180.0);
    float rotation = input->rotation / 100.0f;  /* -1.0 to 1.0 */

    float forward = speed * cosf(direction_rad);
    float right   = -speed * sinf(direction_rad);
    float rot_component = rotation * MAX_MICROSTEP_SPEED;

    float stepper_speeds[NUM_STEPPERS];
    stepper_speeds[1] = forward + right - rot_component;   /* FL */
    stepper_speeds[0] = forward - right + rot_component;   /* FR */
    stepper_speeds[2] = forward - right - rot_component;   /* RL */
    stepper_speeds[3] = forward + right + rot_component;   /* RR */

    /* Keep the commanded speeds inside what the hardware can actually do */
    limit_wheel_speeds(stepper_speeds);

    /* Apply hardware rotation matrix and convert to int32_t */
    for (int i = 0; i < NUM_STEPPERS; i++) {
        stepper_speeds[i] *= hardware_rotation_matrix[i];
        speeds[i] = (int32_t)stepper_speeds[i];
    }

    ESP_LOGD(TAG, "Mecanum: fwd=%.1f right=%.1f rot=%.2f -> FL=%"PRId32" FR=%"PRId32
             " RL=%"PRId32" RR=%"PRId32,
             forward, right, rotation, speeds[1], speeds[0], speeds[2], speeds[3]);
}

#else
#error "No kinematic model selected! Set CONFIG_MOTION_KINEMATIC_CUSTOM or CONFIG_MOTION_KINEMATIC_MECANUM in menuconfig."
#endif
