idf_component_register(SRCS "main.c"
                             "ble_server.c"
                             "stepper_control.c"
                             "tmc2209_uart.c"
                             "tmc2209_diagnostics.c"
                             "kinematics.c"
                             "accel_ramp.c"
                             "battery_monitor.c"
                       PRIV_REQUIRES bt esp_adc esp_driver_gpio esp_driver_uart esp_driver_gptimer nvs_flash
                       INCLUDE_DIRS ".")
