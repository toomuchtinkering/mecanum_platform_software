/*
 * tmc2209_uart.h - TMC2209 single-wire UART driver
 *
 * Implements the TMC2209 register read/write protocol over UART1
 * with CRC8 and echo handling for a shared 4-driver bus.
 */

#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Hardware configuration */
#define TMC_UART_PORT_NUM       1
#define TMC_UART_TX_PIN         19
#define TMC_UART_RX_PIN         18
#define TMC_UART_BAUD_RATE      115200
#define TMC_R_SENSE             0.12f   /* Ohms */
#define TMC_NUM_DRIVERS         4

/* TMC2209 Register addresses */
#define TMC_REG_GCONF          0x00
#define TMC_REG_GSTAT          0x01
#define TMC_REG_IFCNT          0x02
#define TMC_REG_IOIN           0x06
#define TMC_REG_IHOLD_IRUN    0x10
#define TMC_REG_TPOWERDOWN    0x11
#define TMC_REG_TSTEP         0x12
#define TMC_REG_TPWMTHRS      0x13
#define TMC_REG_VACTUAL       0x22
#define TMC_REG_TCOOLTHRS     0x14
#define TMC_REG_SGTHRS        0x40
#define TMC_REG_SG_RESULT     0x41
#define TMC_REG_COOLCONF      0x42
#define TMC_REG_MSCNT         0x6A
#define TMC_REG_MSCURACT      0x6B
#define TMC_REG_CHOPCONF      0x6C
#define TMC_REG_DRV_STATUS    0x6F
#define TMC_REG_PWMCONF       0x70
#define TMC_REG_PWM_SCALE     0x71
#define TMC_REG_PWM_AUTO      0x72

/**
 * @brief Initialize UART1 for TMC2209 communication.
 * @return ESP_OK on success.
 */
esp_err_t tmc2209_uart_init(void);

/**
 * @brief Write a 32-bit value to a TMC2209 register.
 *
 * @param slave_addr Driver address (0-3)
 * @param reg        Register address
 * @param value      32-bit value to write
 * @return ESP_OK on success
 */
esp_err_t tmc2209_write_reg(uint8_t slave_addr, uint8_t reg, uint32_t value);

/**
 * @brief Read a 32-bit value from a TMC2209 register.
 *
 * @param slave_addr Driver address (0-3)
 * @param reg        Register address
 * @param value      Pointer to store the read value
 * @return ESP_OK on success, ESP_ERR_TIMEOUT on no response
 */
esp_err_t tmc2209_read_reg(uint8_t slave_addr, uint8_t reg, uint32_t *value);

/**
 * @brief Initialize all 4 TMC2209 drivers with the motor configuration.
 *        Sets toff, rms_current, microsteps, stealthChop, etc.
 *        Reads back and logs configuration for verification.
 *
 * @return ESP_OK if all drivers initialized successfully.
 */
esp_err_t tmc2209_init_drivers(void);

#ifdef __cplusplus
}
#endif
