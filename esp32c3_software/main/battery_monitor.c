/*
 * battery_monitor.c - Pack voltage sensing via ADC1
 *
 * Not usable on the current board. The ESP32-C3's ADC1 covers GPIO0..GPIO4:
 * GPIO2..GPIO4 drive steppers and GPIO0/GPIO1 are taken by CAN, so no pin is
 * left for a divider. This is kept for a future extension board.
 *
 * A 3S pack reaches 12.6 V fully charged and the ADC tops out around 3.1 V
 * even at maximum attenuation, so a divider is mandatory. With the default
 * 100k/22k pair the ratio is (100+22)/22 = 5.545, putting 12.6 V at roughly
 * 2.27 V -- inside the range where the ESP32-C3 ADC stays reasonably linear,
 * with headroom to spare.
 */

#include "battery_monitor.h"
#include "sdkconfig.h"
#include "esp_log.h"

#ifdef CONFIG_MOTION_BATTERY_MONITOR_ENABLE
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static const char *TAG = "BATTERY";

/* Samples averaged per reading. Motor current on a shared supply makes the
 * rail noisy; averaging costs microseconds and steadies the displayed value. */
#define BATTERY_SAMPLES  16

static adc_oneshot_unit_handle_t s_adc = NULL;
static adc_cali_handle_t s_cali = NULL;
static bool s_ready = false;

esp_err_t battery_monitor_init(void)
{
    /* On the ESP32-C3 the ADC1 channel number equals the GPIO number for
     * GPIO0..GPIO4, so no lookup table is needed. */
    const int gpio = CONFIG_MOTION_BATTERY_ADC_GPIO;
    if (gpio < 0 || gpio > 4) {
        ESP_LOGE(TAG, "GPIO%d is not an ADC1 channel (must be 0..4)", gpio);
        return ESP_ERR_INVALID_ARG;
    }

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = ADC_UNIT_1,
    };
    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &s_adc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_new_unit() failed: %s", esp_err_to_name(err));
        return err;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_12,          /* widest input range */
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_oneshot_config_channel(s_adc, (adc_channel_t)gpio, &chan_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_config_channel() failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Curve fitting uses the factory calibration burned into eFuse. Without it
     * the raw counts are only roughly proportional to volts, so a failure here
     * is worth reporting even though readings continue. */
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT_1,
        .chan = (adc_channel_t)gpio,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ADC calibration unavailable (%s); readings will be approximate",
                 esp_err_to_name(err));
        s_cali = NULL;
    }

    s_ready = true;
    ESP_LOGI(TAG, "Battery monitor on GPIO%d, divider ratio %.3f",
             gpio, CONFIG_MOTION_BATTERY_DIVIDER_MILLI / 1000.0f);
    return ESP_OK;
}

bool battery_monitor_read(float *volts)
{
    if (!s_ready || volts == NULL) {
        return false;
    }

    const int gpio = CONFIG_MOTION_BATTERY_ADC_GPIO;
    int32_t total_mv = 0;
    int taken = 0;

    for (int i = 0; i < BATTERY_SAMPLES; i++) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, (adc_channel_t)gpio, &raw) != ESP_OK) {
            continue;
        }

        int mv = 0;
        if (s_cali != NULL) {
            if (adc_cali_raw_to_voltage(s_cali, raw, &mv) != ESP_OK) {
                continue;
            }
        } else {
            /* Uncalibrated fallback: 12-bit full scale over the ~3.1 V that
             * 12 dB attenuation spans. Good to a few percent, no better. */
            mv = (raw * 3100) / 4095;
        }
        total_mv += mv;
        taken++;
    }

    if (taken == 0) {
        return false;
    }

    const float pin_volts = (total_mv / (float)taken) / 1000.0f;
    *volts = pin_volts * (CONFIG_MOTION_BATTERY_DIVIDER_MILLI / 1000.0f);
    return true;
}

bool battery_monitor_available(void)
{
    return s_ready;
}

#else  /* CONFIG_MOTION_BATTERY_MONITOR_ENABLE */

esp_err_t battery_monitor_init(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

bool battery_monitor_read(float *volts)
{
    (void)volts;
    return false;
}

bool battery_monitor_available(void)
{
    return false;
}

#endif /* CONFIG_MOTION_BATTERY_MONITOR_ENABLE */
