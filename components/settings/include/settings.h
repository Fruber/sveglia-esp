#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* Impostazioni dello schermo, salvate in NVS e modificabili dalla pagina web */
typedef struct {
    uint8_t idle_minutes;     /* 0 = modalita' inattivita' disattivata */
    bool dim_enabled;         /* abbassamento luminosita' (solo nella pagina di inattivita') */
    uint8_t dim_start_h, dim_start_m;
    uint8_t dim_end_h, dim_end_m;   /* la finestra puo' attraversare la mezzanotte */
    uint8_t dim_level;        /* 1..100 */
} settings_t;

esp_err_t settings_init(void);
void settings_get(settings_t *out);
esp_err_t settings_set(const settings_t *s);   /* valida e salva; ESP_ERR_INVALID_ARG se fuori range */
