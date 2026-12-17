/*
 * tmc2209_diagnostics.h - Periodic TMC2209 diagnostics task
 *
 * Reads DRV_STATUS, SG_RESULT and TSTEP at ~1 Hz, logs them, and keeps the
 * latest per-driver state for the BLE telemetry frame to pick up.
 */

#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Driver temperature, as a band rather than a number.
 *
 * The TMC2209 has no temperature output -- only four comparators against fixed
 * thresholds (DRV_STATUS bits 8..11). Five bands is all the resolution there is.
 */
typedef enum {
    TMC_TEMP_OK      = 0,  /**< below 120 C */
    TMC_TEMP_120     = 1,  /**< at or above 120 C */
    TMC_TEMP_143     = 2,  /**< at or above 143 C */
    TMC_TEMP_150     = 3,  /**< at or above 150 C */
    TMC_TEMP_157     = 4,  /**< at or above 157 C -- shutdown is imminent */
} tmc_temp_band_t;

/** Snapshot of one driver, as of the last successful read. */
typedef struct {
    bool     valid;      /**< false until the driver has answered once */
    uint8_t  band;       /**< tmc_temp_band_t */
    uint8_t  faults;     /**< DRV_STATUS[7:0]: otpw, ot, s2ga, s2gb, s2vsa, s2vsb, ola, olb */
    uint16_t sg_result;  /**< StallGuard result, from register 0x41 */
    uint8_t  cs_actual;  /**< DRV_STATUS[20:16] */
    bool     stealth;    /**< StealthChop active */
    bool     standstill; /**< no step pulses seen */
} tmc_driver_status_t;

/**
 * @brief Create and start the TMC diagnostics task.
 * @return ESP_OK on success.
 */
esp_err_t tmc2209_diagnostics_start(void);

/**
 * @brief Copy out the latest snapshot for one driver.
 *
 * @param addr Driver address, 0..TMC_NUM_DRIVERS-1.
 * @param[out] out Receives the snapshot.
 * @return true if @p addr is in range and @p out was written.
 */
bool tmc2209_diagnostics_get(int addr, tmc_driver_status_t *out);

#ifdef __cplusplus
}
#endif
