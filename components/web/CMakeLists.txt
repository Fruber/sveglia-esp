idf_component_register(SRCS "web.c" INCLUDE_DIRS "include"
                       EMBED_TXTFILES "index.html"
                       REQUIRES bme280 thermostat remote net esp_http_server esp_netif alarms audio led media radios sdcard settings
                                app_update esp_app_format esp_system
                                espressif__mdns espressif__cjson)
