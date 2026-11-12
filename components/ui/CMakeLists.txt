idf_component_register(SRCS "ui.c" "ui_alarm.c" "ui_idle.c" "ui_settings.c" "icons.c" INCLUDE_DIRS "include"
                       REQUIRES board led net audio media radios alarms settings lvgl__lvgl espressif__esp_lvgl_port)
