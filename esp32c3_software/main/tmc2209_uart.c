/*
 * tmc2209_uart.c - TMC2209 single-wire UART driver
 *
 * Implements the TMC2209 register read/write protocol over UART1
 * with CRC8, echo handling, and driver initialization.
 */

#include "tmc2209_uart.h"
#include "stepper_control.h"
#include "sdkconfig.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <string.h>
#include <math.h>

static const char *TAG = "TMC";

/* UART mutex to prevent bus contention between tasks */
static SemaphoreHandle_t uart_mutex = NULL;

/* --------------------------------------------------------------------------
 * CRC8 calculation for TMC UART protocol
 * -------------------------------------------------------------------------- */
static uint8_t tmc_crc8(const uint8_t *data, uint8_t len)
{
    uint8_t crc = 0;
    for (uint8_t i = 0; i < len; i++) {
        uint8_t byte = data[i];
        for (uint8_t j = 0; j < 8; j++) {
            if ((crc >> 7) ^ (byte & 0x01)) {
                crc = (crc << 1) ^ 0x07;
            } else {
                crc = crc << 1;
            }
            byte >>= 1;
        }
    }
    return crc;
}

/* --------------------------------------------------------------------------
 * UART initialization
 * -------------------------------------------------------------------------- */
esp_err_t tmc2209_uart_init(void)
{
    ESP_LOGI(TAG, "Initializing UART%d for TMC2209 (TX=%d, RX=%d, %d baud)",
             TMC_UART_PORT_NUM, TMC_UART_TX_PIN, TMC_UART_RX_PIN, TMC_UART_BAUD_RATE);

    uart_config_t uart_config = {
        .baud_rate = TMC_UART_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    esp_err_t ret = uart_driver_install(TMC_UART_PORT_NUM, 256, 256, 0, NULL, 0);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UART driver install failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = uart_param_config(TMC_UART_PORT_NUM, &uart_config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UART param config failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = uart_set_pin(TMC_UART_PORT_NUM, TMC_UART_TX_PIN, TMC_UART_RX_PIN,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "UART set pin failed: %s", esp_err_to_name(ret));
        return ret;
    }

    uart_mutex = xSemaphoreCreateMutex();
    if (uart_mutex == NULL) {
        ESP_LOGE(TAG, "Failed to create UART mutex");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "TMC UART initialized");
    return ESP_OK;
}

/* --------------------------------------------------------------------------
 * Register write
 * -------------------------------------------------------------------------- */
esp_err_t tmc2209_write_reg(uint8_t slave_addr, uint8_t reg, uint32_t value)
{
    uint8_t datagram[7];
    datagram[0] = 0x05;                    /* Sync */
    datagram[1] = slave_addr;              /* Slave address */
    datagram[2] = reg | 0x80;              /* Register + write flag */
    datagram[3] = (value >> 24) & 0xFF;    /* Data MSB */
    datagram[4] = (value >> 16) & 0xFF;
    datagram[5] = (value >> 8)  & 0xFF;
    datagram[6] = value & 0xFF;            /* Data LSB */

    uint8_t crc = tmc_crc8(datagram, 7);

    /* Build the full packet: datagram + CRC */
    uint8_t packet[8];
    memcpy(packet, datagram, 7);
    packet[7] = crc;

    if (xSemaphoreTake(uart_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    /* Flush RX buffer before sending */
    uart_flush_input(TMC_UART_PORT_NUM);

    /* Send write datagram */
    uart_write_bytes(TMC_UART_PORT_NUM, packet, 8);
    uart_wait_tx_done(TMC_UART_PORT_NUM, pdMS_TO_TICKS(10));

    /* Discard echo bytes (single-wire UART echoes back what we sent) */
    uint8_t echo[8];
    uart_read_bytes(TMC_UART_PORT_NUM, echo, 8, pdMS_TO_TICKS(10));

    xSemaphoreGive(uart_mutex);

    ESP_LOGV(TAG, "Write [%d] reg=0x%02X val=0x%08"PRIX32, slave_addr, reg, value);
    return ESP_OK;
}

/* --------------------------------------------------------------------------
 * Register read
 * -------------------------------------------------------------------------- */
esp_err_t tmc2209_read_reg(uint8_t slave_addr, uint8_t reg, uint32_t *value)
{
    /* Build read request datagram */
    uint8_t req[3];
    req[0] = 0x05;           /* Sync */
    req[1] = slave_addr;     /* Slave address */
    req[2] = reg;            /* Register (no write flag) */

    uint8_t crc = tmc_crc8(req, 3);

    /* Full packet: request + CRC */
    uint8_t packet[4];
    memcpy(packet, req, 3);
    packet[3] = crc;

    if (xSemaphoreTake(uart_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    /* Flush RX buffer */
    uart_flush_input(TMC_UART_PORT_NUM);

    /* Send read request */
    uart_write_bytes(TMC_UART_PORT_NUM, packet, 4);
    uart_wait_tx_done(TMC_UART_PORT_NUM, pdMS_TO_TICKS(10));

    /* Discard echo of our request (4 bytes) */
    uint8_t echo[4];
    int echo_len = uart_read_bytes(TMC_UART_PORT_NUM, echo, 4, pdMS_TO_TICKS(10));
    if (echo_len < 4) {
        ESP_LOGW(TAG, "Read echo short: got %d bytes", echo_len);
    }

    /* Read response: sync + master_addr + reg_addr + data[4] + CRC = 8 bytes */
    uint8_t response[8];
    int resp_len = uart_read_bytes(TMC_UART_PORT_NUM, response, 8, pdMS_TO_TICKS(20));

    xSemaphoreGive(uart_mutex);

    if (resp_len < 8) {
        ESP_LOGW(TAG, "Read [%d] reg=0x%02X timeout (got %d bytes)", slave_addr, reg, resp_len);
        return ESP_ERR_TIMEOUT;
    }

    /* Verify CRC */
    uint8_t resp_crc = tmc_crc8(response, 7);
    if (resp_crc != response[7]) {
        ESP_LOGW(TAG, "Read [%d] reg=0x%02X CRC mismatch (calc=0x%02X, got=0x%02X)",
                 slave_addr, reg, resp_crc, response[7]);
        return ESP_ERR_INVALID_CRC;
    }

    /* Extract 32-bit value (MSB first) */
    *value = ((uint32_t)response[3] << 24) |
             ((uint32_t)response[4] << 16) |
             ((uint32_t)response[5] << 8)  |
             ((uint32_t)response[6]);

    ESP_LOGV(TAG, "Read [%d] reg=0x%02X = 0x%08"PRIX32, slave_addr, reg, *value);
    return ESP_OK;
}

/* --------------------------------------------------------------------------
 * Helper: compute IRUN value from RMS current and R_SENSE
 *
 * Formula from TMC2209 datasheet:
 *   I_RMS = (IRUN + 1) / 32 * V_FS / R_SENSE * 1/sqrt(2)
 *   V_FS = 0.325V (internal reference, I_scale_analog = 0)
 *
 *   IRUN = (I_RMS * R_SENSE * 32 * sqrt(2) / 0.325) - 1
 * -------------------------------------------------------------------------- */
static uint8_t compute_irun(uint16_t rms_current_ma)
{
    float current_a = rms_current_ma / 1000.0f;
    float v_fs = 0.325f;  /* Internal reference voltage */
    float irun_f = (current_a * TMC_R_SENSE * 32.0f * sqrtf(2.0f) / v_fs) - 1.0f;

    int irun = (int)(irun_f + 0.5f);  /* Round */
    if (irun < 0) irun = 0;
    if (irun > 31) irun = 31;

    return (uint8_t)irun;
}

/* --------------------------------------------------------------------------
 * Helper: microstep count to mres register bits
 * -------------------------------------------------------------------------- */
static uint8_t microsteps_to_mres(uint16_t microsteps)
{
    switch (microsteps) {
        case 256: return 0;
        case 128: return 1;
        case  64: return 2;
        case  32: return 3;
        case  16: return 4;
        case   8: return 5;
        case   4: return 6;
        case   2: return 7;
        case   1: return 8;  /* Full step */
        default:  return 2;  /* Default to 64 */
    }
}

/* --------------------------------------------------------------------------
 * Initialize all 4 TMC2209 drivers
 * -------------------------------------------------------------------------- */
esp_err_t tmc2209_init_drivers(void)
{
    uint8_t irun = compute_irun(CONFIG_MOTION_MOTOR_RMS_CURRENT);
    uint8_t mres = microsteps_to_mres(MICROSTEPPING);

    ESP_LOGI(TAG, "Initializing %d TMC2209 drivers (IRUN=%d, microsteps=%d, mres=%d)",
             TMC_NUM_DRIVERS, irun, MICROSTEPPING, mres);

    for (int addr = 0; addr < TMC_NUM_DRIVERS; addr++) {
        ESP_LOGI(TAG, "--- Initializing Stepper Motor %d ---", addr);

        /* Small delay between driver inits for bus stability */
        vTaskDelay(pdMS_TO_TICKS(10));

        /* GCONF: en_spreadcycle=0 (stealthChop), pdn_disable=1 (UART mode),
         * mstep_reg_select=1 (use MRES from register) */
        uint32_t gconf = (1U << 6) |  /* pdn_disable = 1 */
                          (1U << 7);   /* mstep_reg_select = 1 */
        /* en_spreadcycle bit 2 = 0 for stealthChop */
        tmc2209_write_reg(addr, TMC_REG_GCONF, gconf);

        /* CHOPCONF: read-modify-write to preserve factory defaults (vsense, hstrt, hend) */
        uint32_t chopconf;
        if (tmc2209_read_reg(addr, TMC_REG_CHOPCONF, &chopconf) != ESP_OK) {
            chopconf = 0x10000053;  /* TMC2209 power-on default */
        }
        chopconf = (chopconf & ~(0x0FU << 24)) | ((uint32_t)mres << 24);  /* Set mres */
        chopconf = (chopconf & ~0x0FU) | 5U;                              /* Set toff=5 */
        chopconf |= (1U << 30);                                           /* intpol=1 */
        tmc2209_write_reg(addr, TMC_REG_CHOPCONF, chopconf);

        /* IHOLD_IRUN: ihold=0, irun=computed, iholddelay=6 */
        uint32_t ihold_irun = ((uint32_t)0 & 0x1F) |          /* IHOLD [4:0] */
                              (((uint32_t)irun & 0x1F) << 8) | /* IRUN [12:8] */
                              ((uint32_t)6 << 16);              /* IHOLDDELAY [19:16] */
        tmc2209_write_reg(addr, TMC_REG_IHOLD_IRUN, ihold_irun);

        /* TPOWERDOWN: power-down delay */
        tmc2209_write_reg(addr, TMC_REG_TPOWERDOWN, 20);

        /* TPWMTHRS: 0 = only StealthChop (no automatic SpreadCycle switch) */
        tmc2209_write_reg(addr, TMC_REG_TPWMTHRS, 0);

        /* PWMCONF: read-modify-write to preserve factory-tuned PWM parameters
         * (pwm_ofs, pwm_grad, pwm_reg, pwm_lim, pwm_freq) */
        uint32_t pwmconf;
        if (tmc2209_read_reg(addr, TMC_REG_PWMCONF, &pwmconf) != ESP_OK) {
            pwmconf = 0xC10D0024;  /* TMC2209 power-on default */
        }
        pwmconf |= (1U << 18);                                  /* pwm_autoscale = 1 */
        pwmconf |= (1U << 19);                                  /* pwm_autograd = 1 */
        pwmconf = (pwmconf & ~(3U << 20)) | (1U << 20);         /* freewheel = 01 */
        tmc2209_write_reg(addr, TMC_REG_PWMCONF, pwmconf);

        /* COOLCONF: seimin=1 */
        uint32_t coolconf = (1U << 15);  /* seimin = 1 */
        tmc2209_write_reg(addr, TMC_REG_COOLCONF, coolconf);

        /* Wait for driver to process writes */
        vTaskDelay(pdMS_TO_TICKS(20));

        /* ---------- Read back and log verification ---------- */
        uint32_t readval;

        /* CHOPCONF readback */
        if (tmc2209_read_reg(addr, TMC_REG_CHOPCONF, &readval) == ESP_OK) {
            uint16_t ms_read;
            uint8_t mres_read = (readval >> 24) & 0x0F;
            switch (mres_read) {
                case 0: ms_read = 256; break;
                case 1: ms_read = 128; break;
                case 2: ms_read = 64;  break;
                case 3: ms_read = 32;  break;
                case 4: ms_read = 16;  break;
                case 5: ms_read = 8;   break;
                case 6: ms_read = 4;   break;
                case 7: ms_read = 2;   break;
                case 8: ms_read = 1;   break;
                default: ms_read = 0;  break;
            }
            ESP_LOGI(TAG, "[%d] microsteps: %d", addr, ms_read);
        }

        /* GCONF readback */
        if (tmc2209_read_reg(addr, TMC_REG_GCONF, &readval) == ESP_OK) {
            ESP_LOGI(TAG, "[%d] I_scale_analog: %"PRIu32, addr, (readval >> 0) & 1);
            ESP_LOGI(TAG, "[%d] internal_Rsense: %"PRIu32, addr, (readval >> 1) & 1);
            ESP_LOGI(TAG, "[%d] en_spreadCycle: %"PRIu32, addr, (readval >> 2) & 1);
            ESP_LOGI(TAG, "[%d] pdn_disable: %"PRIu32, addr, (readval >> 6) & 1);
        }

        /* IHOLD_IRUN readback */
        if (tmc2209_read_reg(addr, TMC_REG_IHOLD_IRUN, &readval) == ESP_OK) {
            ESP_LOGI(TAG, "[%d] Ihold: %"PRIu32, addr, readval & 0x1F);
            ESP_LOGI(TAG, "[%d] Irun: %"PRIu32, addr, (readval >> 8) & 0x1F);
        }

        /* COOLCONF readback */
        if (tmc2209_read_reg(addr, TMC_REG_COOLCONF, &readval) == ESP_OK) {
            ESP_LOGI(TAG, "[%d] seimin: %"PRIu32, addr, (readval >> 15) & 1);
        }

        /* DRV_STATUS readback */
        if (tmc2209_read_reg(addr, TMC_REG_DRV_STATUS, &readval) == ESP_OK) {
            ESP_LOGI(TAG, "[%d] diss2vs: %"PRIu32, addr, (readval >> 12) & 1);
            ESP_LOGI(TAG, "[%d] diss2g: %"PRIu32, addr, (readval >> 10) & 1);
            ESP_LOGI(TAG, "[%d] stealth: %"PRIu32, addr, (readval >> 30) & 1);
        }

        /* TPWMTHRS readback */
        if (tmc2209_read_reg(addr, TMC_REG_TPWMTHRS, &readval) == ESP_OK) {
            ESP_LOGI(TAG, "[%d] TPWMTHRS: %"PRIu32, addr, readval);
        }

        /* PWMCONF readback */
        if (tmc2209_read_reg(addr, TMC_REG_PWMCONF, &readval) == ESP_OK) {
            ESP_LOGI(TAG, "[%d] freewheel: %"PRIu32, addr, (readval >> 20) & 0x03);
            ESP_LOGI(TAG, "[%d] pwm_autoscale: %"PRIu32, addr, (readval >> 18) & 1);
            ESP_LOGI(TAG, "[%d] pwm_autograd: %"PRIu32, addr, (readval >> 19) & 1);
        }

        ESP_LOGI(TAG, "--- Stepper Motor %d initialized ---", addr);
    }

    /* Allow StealthChop auto-tuning to settle before stepping begins */
    ESP_LOGI(TAG, "Waiting 250 ms for StealthChop auto-tuning to settle...");
    vTaskDelay(pdMS_TO_TICKS(250));

    ESP_LOGI(TAG, "All TMC2209 drivers initialized");
    return ESP_OK;
}
