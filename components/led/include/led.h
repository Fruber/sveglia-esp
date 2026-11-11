#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* LED WS2812B su GPIO 10 (numero di LED configurabile) */
#define LED_PIN    10
#define LED_COUNT  1

esp_err_t led_init(void);
/* Imposta il colore (tutti i LED) e lo mostra se acceso */
void led_set_color(uint8_t r, uint8_t g, uint8_t b);
void led_get_color(uint8_t *r, uint8_t *g, uint8_t *b);
void led_set_enabled(bool on);
bool led_is_enabled(void);
