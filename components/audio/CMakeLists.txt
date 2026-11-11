idf_component_register(SRCS "audio.c" INCLUDE_DIRS "include"
                       REQUIRES esp_driver_i2s esp_http_client esp-tls esp_ringbuf freertos
                                chmorgan__esp-libhelix-mp3 board)
