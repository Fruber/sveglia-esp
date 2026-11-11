#pragma once
#include "esp_err.h"
#include "lvgl.h"

/* WT32-SC01-PLUS (ESP32-S3): display ST7796 i80 8-bit, touch FT5x06 I2C, LVGL via esp_lvgl_port */
#define BOARD_LCD_H_RES 480
#define BOARD_LCD_V_RES 320

#define BOARD_PIN_LCD_WR   47
#define BOARD_PIN_LCD_DC   0
#define BOARD_PIN_LCD_RST  4
#define BOARD_PIN_LCD_BL   45
#define BOARD_PIN_TP_SDA   6
#define BOARD_PIN_TP_SCL   5

/* I2S audio (amplifier) */
#define BOARD_PIN_I2S_BCLK 36
#define BOARD_PIN_I2S_LRC  35
#define BOARD_PIN_I2S_DOUT 37

/* Encoder rotativo con pulsante */
#define BOARD_PIN_ENC_A    14
#define BOARD_PIN_ENC_B    13
#define BOARD_PIN_ENC_BTN  21

/* microSD (SPI) */
#define BOARD_PIN_SD_CS    41
#define BOARD_PIN_SD_CLK   39
#define BOARD_PIN_SD_MOSI  40
#define BOARD_PIN_SD_MISO  38

esp_err_t board_init(void);
void board_set_backlight(uint8_t percent);
lv_display_t *board_display(void);

/* Encoder rotativo (A=GPIO14, B=GPIO13) + pulsante (GPIO21, attivo basso).
 * `delta` = passi (quarti di scatto) dall'ultima lettura, con segno; `pressed` = pulsante premuto. */
void board_encoder_read(int *delta, bool *pressed);
