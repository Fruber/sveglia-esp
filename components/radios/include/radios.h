#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* Lista web radio salvata in NVS (modificabile da web, selezionabile da display) */
#define RADIOS_MAX       20
#define RADIO_NAME_MAX   32
#define RADIO_URL_MAX    160

typedef struct {
    char name[RADIO_NAME_MAX];
    char url[RADIO_URL_MAX];
} radio_t;

esp_err_t radios_init(void);                 /* carica da NVS; se vuota inserisce una stazione di esempio */
int radios_count(void);
bool radios_get(int index, radio_t *out);
esp_err_t radios_add(const char *name, const char *url);   /* ESP_ERR_INVALID_ARG / ESP_ERR_NO_MEM (lista piena) */
esp_err_t radios_remove(int index);
