/*
 * tmc2209_diagnostics.c - Periodic TMC2209 diagnostics task
 *
 * Reads DRV_STATUS, SG_RESULT and TSTEP at ~1 Hz, logs them, and publishes the
 * latest per-driver state for the BLE telemetry frame.
 * Low priority task that must not interfere with step generation.
 */

#include "tmc2209_diagnostics.h"
#include "tmc2209_uart.h"
#include "sdkconfig.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <inttypes.h>

static const char *TAG = "TMC_DIAG";

#define TMC_DIAG_TASK_STACK   2560
#define TMC_DIAG_TASK_PRIO    2
#define TMC_DIAG_INTERVAL_MS  1000

/* DRV_STATUS bit positions, TMC2209 datasheet section 5.5.
 *
 * The layout differs from the TMC2130's: the fault flags are in the low byte,
 * and the StallGuard result has a register of its own, 0x41.
 */
#define DRV_STATUS_OTPW    (1u << 0)
#define DRV_STATUS_OT      (1u << 1)
#define DRV_STATUS_S2GA    (1u << 2)
#define DRV_STATUS_S2GB    (1u << 3)
#define DRV_STATUS_S2VSA   (1u << 4)
#define DRV_STATUS_S2VSB   (1u << 5)
#define DRV_STATUS_OLA     (1u << 6)
#define DRV_STATUS_OLB     (1u << 7)
#define DRV_STATUS_T120    (1u << 8)
#define DRV_STATUS_T143    (1u << 9)
#define DRV_STATUS_T150    (1u << 10)
#define DRV_STATUS_T157    (1u << 11)

/* The eight fault flags occupy the low byte exactly, so the wire format can
 * carry them verbatim rather than re-encoding one bit at a time. */
#define DRV_STATUS_FAULT_MASK  0xFFu

static tmc_driver_status_t s_status[TMC_NUM_DRIVERS];
static portMUX_TYPE s_status_lock = portMUX_INITIALIZER_UNLOCKED;

static uint8_t temperature_band(uint32_t drv_status)
{
    /* Highest threshold first: the flags are cumulative, so a driver at 158 C
     * asserts all four. */
    if (drv_status & DRV_STATUS_T157) return TMC_TEMP_157;
    if (drv_status & DRV_STATUS_T150) return TMC_TEMP_150;
    if (drv_status & DRV_STATUS_T143) return TMC_TEMP_143;
    if (drv_status & DRV_STATUS_T120) return TMC_TEMP_120;
    return TMC_TEMP_OK;
}

static const char *band_name(uint8_t band)
{
    switch (band) {
    case TMC_TEMP_120: return ">=120C";
    case TMC_TEMP_143: return ">=143C";
    case TMC_TEMP_150: return ">=150C";
    case TMC_TEMP_157: return ">=157C";
    default:           return "<120C";
    }
}

bool tmc2209_diagnostics_get(int addr, tmc_driver_status_t *out)
{
    if (addr < 0 || addr >= TMC_NUM_DRIVERS || out == NULL) {
        return false;
    }
    taskENTER_CRITICAL(&s_status_lock);
    *out = s_status[addr];
    taskEXIT_CRITICAL(&s_status_lock);
    return true;
}

static void publish(int addr, const tmc_driver_status_t *status)
{
    taskENTER_CRITICAL(&s_status_lock);
    s_status[addr] = *status;
    taskEXIT_CRITICAL(&s_status_lock);
}

static void tmc_diagnostics_task(void *arg)
{
    ESP_LOGI(TAG, "TMC diagnostics task started (interval=%d ms)", TMC_DIAG_INTERVAL_MS);

    while (1) {
        for (int addr = 0; addr < TMC_NUM_DRIVERS; addr++) {
            uint32_t drv_status = 0;
            uint32_t sg_result = 0;
            uint32_t tstep = 0;

            esp_err_t ret1 = tmc2209_read_reg(addr, TMC_REG_DRV_STATUS, &drv_status);
            esp_err_t ret2 = tmc2209_read_reg(addr, TMC_REG_TSTEP, &tstep);
            /* StallGuard is its own register on the TMC2209, unlike the 2130. */
            esp_err_t ret3 = tmc2209_read_reg(addr, TMC_REG_SG_RESULT, &sg_result);

            if (ret1 != ESP_OK || ret2 != ESP_OK) {
                tmc_driver_status_t missing = { 0 };
                publish(addr, &missing);
                ESP_LOGW(TAG, "[%d] Failed to read diagnostics", addr);
                continue;
            }

            tmc_driver_status_t status = {
                .valid      = true,
                .band       = temperature_band(drv_status),
                .faults     = (uint8_t)(drv_status & DRV_STATUS_FAULT_MASK),
                .sg_result  = (ret3 == ESP_OK) ? (uint16_t)(sg_result & 0x3FF) : 0,
                .cs_actual  = (uint8_t)((drv_status >> 16) & 0x1F),
                .stealth    = ((drv_status >> 30) & 1) != 0,
                .standstill = ((drv_status >> 31) & 1) != 0,
            };
            publish(addr, &status);

            ESP_LOGI(TAG, "[%d] SG=%3u CS=%2u %s %s | temp=%s "
                     "ot=%u otpw=%u ola=%u olb=%u s2ga=%u s2gb=%u tstep=%"PRIu32,
                     addr, status.sg_result, status.cs_actual,
                     status.stealth ? "stealth" : "spread",
                     status.standstill ? "standstill" : "moving",
                     band_name(status.band),
                     (unsigned)((drv_status & DRV_STATUS_OT)   != 0),
                     (unsigned)((drv_status & DRV_STATUS_OTPW) != 0),
                     (unsigned)((drv_status & DRV_STATUS_OLA)  != 0),
                     (unsigned)((drv_status & DRV_STATUS_OLB)  != 0),
                     (unsigned)((drv_status & DRV_STATUS_S2GA) != 0),
                     (unsigned)((drv_status & DRV_STATUS_S2GB) != 0),
                     tstep);

            if (drv_status & DRV_STATUS_OT) {
                ESP_LOGE(TAG, "[%d] OVERTEMPERATURE -- driver output disabled!", addr);
            } else if (drv_status & DRV_STATUS_OTPW) {
                ESP_LOGW(TAG, "[%d] Over-temperature pre-warning (%s)",
                         addr, band_name(status.band));
            }
            if (drv_status & (DRV_STATUS_S2GA | DRV_STATUS_S2GB)) {
                ESP_LOGE(TAG, "[%d] SHORT TO GROUND (A=%u B=%u)!", addr,
                         (unsigned)((drv_status & DRV_STATUS_S2GA) != 0),
                         (unsigned)((drv_status & DRV_STATUS_S2GB) != 0));
            }
            if (drv_status & (DRV_STATUS_S2VSA | DRV_STATUS_S2VSB)) {
                ESP_LOGE(TAG, "[%d] SHORT TO SUPPLY (A=%u B=%u)!", addr,
                         (unsigned)((drv_status & DRV_STATUS_S2VSA) != 0),
                         (unsigned)((drv_status & DRV_STATUS_S2VSB) != 0));
            }
            if (drv_status & (DRV_STATUS_OLA | DRV_STATUS_OLB)) {
                ESP_LOGD(TAG, "[%d] Open load (A=%u B=%u) - normal at low speed", addr,
                         (unsigned)((drv_status & DRV_STATUS_OLA) != 0),
                         (unsigned)((drv_status & DRV_STATUS_OLB) != 0));
            }
        }

        vTaskDelay(pdMS_TO_TICKS(TMC_DIAG_INTERVAL_MS));
    }
}

esp_err_t tmc2209_diagnostics_start(void)
{
    memset(s_status, 0, sizeof(s_status));

    BaseType_t ret = xTaskCreate(tmc_diagnostics_task,
                                 "tmc_diag",
                                 TMC_DIAG_TASK_STACK,
                                 NULL,
                                 TMC_DIAG_TASK_PRIO,
                                 NULL);
    return (ret == pdPASS) ? ESP_OK : ESP_FAIL;
}
