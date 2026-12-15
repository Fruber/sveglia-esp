idf_component_register(SRCS "remote.c" INCLUDE_DIRS "include"
                       REQUIRES thermostat bme280 esp_netif nvs_flash freertos esp_hw_support esp_app_format espressif__mqtt espressif__cjson)
