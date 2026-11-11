idf_component_register(SRCS "board.c" INCLUDE_DIRS "include"
                       REQUIRES esp_lcd driver lvgl__lvgl espressif__esp_lvgl_port
                       PRIV_REQUIRES esp_driver_i2c esp_driver_ledc esp_driver_pcnt esp_driver_gpio
                                     espressif__esp_lcd_st7796 espressif__esp_lcd_touch_ft5x06)
