#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* Sensore GY-BME280 su un bus I2C dedicato (il touch usa I2C_NUM_1 sui pin 5/6) */
#define BME280_PIN_SDA  12
#define BME280_PIN_SCL  11

/* Avvia il bus e un task che legge il sensore ogni 5 s. Se il sensore manca restituisce errore e non parte nulla. */
esp_err_t bme280_init(void);
/* Ultima misura: temperatura in C, umidita' in %, pressione in hPa. false se non c'e' ancora una misura valida. */
bool bme280_get(float *temp_c, float *hum_pct, float *press_hpa);
/* Correzione in gradi sommata alla temperatura restituita da bme280_get */
void bme280_set_offset(float delta_c);
