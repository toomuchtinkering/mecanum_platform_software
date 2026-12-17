/*
 * battery_monitor.h - Pack voltage sensing via ADC1
 *
 * Reads the battery through a resistive divider and reports the pack voltage.
 * Disabled by default and not usable on the current board, which has no free
 * ADC1 pin -- see CONFIG_MOTION_BATTERY_MONITOR_ENABLE for the pin budget.
 * Kept for a future extension board.
 */

#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Configure ADC1 for battery sensing.
 *
 * @return ESP_OK on success, or ESP_ERR_NOT_SUPPORTED when the monitor is
 *         disabled in Kconfig (which is not an error -- callers may ignore it).
 */
esp_err_t battery_monitor_init(void);

/**
 * @brief Read the pack voltage.
 *
 * Averages several samples to settle the noise a switching motor supply puts
 * on the rail.
 *
 * @param[out] volts Pack voltage, valid only when this returns true.
 * @return true if a reading was taken, false when disabled or unavailable.
 */
bool battery_monitor_read(float *volts);

/** @return true if the monitor is enabled and initialised. */
bool battery_monitor_available(void);

#ifdef __cplusplus
}
#endif
