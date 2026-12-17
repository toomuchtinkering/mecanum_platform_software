/*
 * stepper_control.c - Hardware timer-driven stepper motor control
 *
 * Uses ESP-IDF gptimer with phase accumulator (Bresenham) approach
 * to generate step pulses for 4 stepper motors from a single timer ISR.
 */

#include "stepper_control.h"
#include "sdkconfig.h"
#include "driver/gptimer.h"
#include "driver/gpio.h"
#include "soc/gpio_struct.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "STEPPER";

/* Pin definitions - must match hardware wiring */
static const gpio_num_t step_pins[NUM_STEPPERS] = {
    GPIO_NUM_2,  /* Stepper 0 - FR */
    GPIO_NUM_4,  /* Stepper 1 - FL */
    GPIO_NUM_6,  /* Stepper 2 - RL */
    GPIO_NUM_8,  /* Stepper 3 - RR */
};

static const gpio_num_t dir_pins[NUM_STEPPERS] = {
    GPIO_NUM_3,  /* Stepper 0 - FR */
    GPIO_NUM_5,  /* Stepper 1 - FL */
    GPIO_NUM_7,  /* Stepper 2 - RL */
    GPIO_NUM_10, /* Stepper 3 - RR (GPIO 9 skipped - boot button) */
};

/* Phase accumulators and speed values shared with ISR */
static volatile int32_t isr_speeds[NUM_STEPPERS];       /* current speed in µsteps/s */
static volatile uint32_t phase_accum[NUM_STEPPERS];      /* phase accumulators */

/* ISR-level speed watchdog: if stepper_set_speeds() isn't called within
 * this many ISR ticks, the ISR itself zeros all speeds.  This is critical
 * on single-core ESP32-C3 where NimBLE (prio 21) can starve the motor task. */
static volatile uint32_t isr_watchdog_counter = 0;
#define ISR_WATCHDOG_TICKS  (STEPPER_TIMER_FREQ_HZ / 2)  /* 500 ms at 200 kHz = 100000 */

static gptimer_handle_t step_timer = NULL;

/* See stepper_set_speeds() */
#define SPEED_LOG_INTERVAL  50
static uint32_t log_counter = 0;

/**
 * Timer ISR callback - runs at STEPPER_TIMER_FREQ_HZ (200 kHz).
 * For each stepper, uses phase accumulator to determine when to step.
 */
static bool IRAM_ATTR step_timer_isr(gptimer_handle_t timer,
                                      const gptimer_alarm_event_data_t *edata,
                                      void *user_ctx)
{
    /* ISR-level watchdog: zero speeds if no update from motor task */
    if (isr_watchdog_counter < ISR_WATCHDOG_TICKS) {
        isr_watchdog_counter++;
    } else {
        /* Timeout - force-stop all motors from ISR context */
        for (int i = 0; i < NUM_STEPPERS; i++) {
            isr_speeds[i] = 0;
        }
    }

    /* Decide which motors step on this tick, accumulating the GPIO writes
     * into masks instead of driving each motor separately.  Batched, the
     * 200 ns pulse-width wait is paid once per tick and not once per stepping
     * motor, which would take up to 800 ns of the 5 us ISR budget. */
    uint32_t step_mask = 0;
    uint32_t dir_set   = 0;
    uint32_t dir_clear = 0;

    for (int i = 0; i < NUM_STEPPERS; i++) {
        /* Read the volatile once: it cannot change under us here (the task
         * that writes it cannot preempt this ISR), and one load is cheaper
         * than one per use. */
        int32_t speed = isr_speeds[i];

        /* Unsigned negation rather than -speed: well defined for every
         * input, including INT32_MIN. */
        uint32_t abs_speed = (speed >= 0) ? (uint32_t)speed
                                         : 0u - (uint32_t)speed;
        if (abs_speed == 0) {
            continue;
        }

        phase_accum[i] += abs_speed;

        if (phase_accum[i] < STEPPER_TIMER_FREQ_HZ) {
            continue;
        }
        phase_accum[i] -= STEPPER_TIMER_FREQ_HZ;

        if (speed >= 0) {
            dir_set   |= (1U << dir_pins[i]);
        } else {
            dir_clear |= (1U << dir_pins[i]);
        }
        step_mask |= (1U << step_pins[i]);
    }

    if (step_mask == 0) {
        return false;
    }

    /* Direction first: the TMC2209 samples DIR on the STEP rising edge, so
     * these must land before the pulse. */
    if (dir_set != 0) {
        GPIO.out_w1ts.val = dir_set;
    }
    if (dir_clear != 0) {
        GPIO.out_w1tc.val = dir_clear;
    }

    /* One pulse for every motor stepping this tick */
    GPIO.out_w1ts.val = step_mask;

    /* Minimum pulse width ~200 ns for TMC2209 (32 NOPs at 160 MHz) */
    __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop");
    __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop");
    __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop");
    __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop");
    __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop");
    __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop");
    __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop");
    __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop"); __asm volatile("nop");

    GPIO.out_w1tc.val = step_mask;

    return false; /* No task wakeup needed */
}

esp_err_t stepper_control_init(void)
{
    ESP_LOGI(TAG, "Initializing stepper GPIO pins");

    /* Configure STEP and DIR pins as outputs */
    gpio_config_t io_conf = {
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
        .pin_bit_mask = 0,
    };

    for (int i = 0; i < NUM_STEPPERS; i++) {
        io_conf.pin_bit_mask |= (1ULL << step_pins[i]);
        io_conf.pin_bit_mask |= (1ULL << dir_pins[i]);
    }

    esp_err_t ret = gpio_config(&io_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "GPIO config failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Set all pins LOW initially */
    for (int i = 0; i < NUM_STEPPERS; i++) {
        gpio_set_level(step_pins[i], 0);
        gpio_set_level(dir_pins[i], 0);
        isr_speeds[i] = 0;
        phase_accum[i] = 0;
    }

    /* Configure gptimer */
    ESP_LOGI(TAG, "Configuring gptimer at %d Hz", STEPPER_TIMER_FREQ_HZ);

    gptimer_config_t timer_config = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,  /* 1 MHz resolution (1 µs per tick) */
        .intr_priority = 0,
        .flags = {
            .intr_shared = false,
        },
    };

    ret = gptimer_new_timer(&timer_config, &step_timer);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create timer: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Set alarm to fire at 200 kHz (every 5 µs = 5 ticks at 1 MHz) */
    gptimer_alarm_config_t alarm_config = {
        .alarm_count = 5,  /* 5 µs */
        .reload_count = 0,
        .flags = {
            .auto_reload_on_alarm = true,
        },
    };

    ret = gptimer_set_alarm_action(step_timer, &alarm_config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set alarm: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Register ISR callback */
    gptimer_event_callbacks_t cbs = {
        .on_alarm = step_timer_isr,
    };

    ret = gptimer_register_event_callbacks(step_timer, &cbs, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register ISR: %s", esp_err_to_name(ret));
        return ret;
    }

    /* Enable and start the timer */
    ret = gptimer_enable(step_timer);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to enable timer: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = gptimer_start(step_timer);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start timer: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "Stepper control initialized - timer running at %d Hz", STEPPER_TIMER_FREQ_HZ);
    return ESP_OK;
}

void stepper_set_speeds(const int32_t speeds[NUM_STEPPERS])
{
    /* No critical section needed: each int32_t write is atomic on 32-bit
     * RISC-V.  Using portENTER_CRITICAL here would disable the 200 kHz
     * step timer ISR and cause micro-stalls at high motor speeds. */
    for (int i = 0; i < NUM_STEPPERS; i++) {
        isr_speeds[i] = speeds[i];
    }

    /* Throttled to ~2 Hz: this runs at the ramp update rate (~100 Hz), and a
     * line per call does not fit through a 115200 baud console.  ESP_LOG
     * blocks on the UART, so an unthrottled line here would stall the motor
     * task and let the 500 ms ISR watchdog cut the motors. */
    if (++log_counter >= SPEED_LOG_INTERVAL) {
        log_counter = 0;
        ESP_LOGD(TAG, "Speeds [0]=%"PRId32" [1]=%"PRId32" [2]=%"PRId32" [3]=%"PRId32" µsteps/s",
                 speeds[0], speeds[1], speeds[2], speeds[3]);
    }
}

void stepper_feed_watchdog(void)
{
    isr_watchdog_counter = 0;
}

