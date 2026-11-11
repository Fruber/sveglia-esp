#pragma once
#include <stdbool.h>
#include "esp_err.h"

#define SDCARD_MOUNT_POINT "/sdcard"

/* microSD in SPI (pin in board.h), FAT montata su /sdcard. Non fatale se la scheda manca. */
esp_err_t sdcard_mount(void);
bool sdcard_is_mounted(void);
