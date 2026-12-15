idf_component_register(SRCS "thermostat.c" "panels.c" INCLUDE_DIRS "include"
                       REQUIRES bme280 net nvs_flash freertos esp_driver_gpio esp_timer lwip esp_hw_support)
