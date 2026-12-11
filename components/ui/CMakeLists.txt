idf_component_register(SRCS "ui.c" "ui_alarm.c" "ui_idle.c" "ui_settings.c" "ui_timer.c" "ui_thermo.c" "icons.c" "icons_env.c" "lv_mem_psram.c" INCLUDE_DIRS "include"
                       REQUIRES bme280 thermostat board led net audio media radios alarms settings lvgl__lvgl espressif__esp_lvgl_port)

# l'allocatore di LVGL e' referenziato solo dalla libreria lvgl: forza il link di lv_mem_psram.c
foreach(sym lv_mem_init lv_mem_deinit lv_malloc_core lv_realloc_core lv_free_core lv_mem_add_pool lv_mem_remove_pool lv_mem_monitor_core lv_mem_test_core)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ${sym}")
endforeach()
