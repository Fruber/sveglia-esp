#pragma once
#include <stdbool.h>
#include "esp_err.h"

/* Piu' pannelli (schede) sulla stessa rete: ognuno ha il suo programma, il rele' si chiude se almeno uno
 * chiede calore. Si scambiano in UDP la propria richiesta e lo stato attivo/disattivo di tutti i pannelli. */

#define PANELS_MAX 4

typedef struct {
    bool online;    /* questo pannello, o uno sentito negli ultimi 15 s */
    bool demand;    /* chiede calore secondo il suo programma */
    bool enabled;   /* false = disattivato: la sua richiesta non conta (stato sincronizzato) */
} panel_info_t;

esp_err_t panels_init(void);                  /* dopo nvs e netif */
int panels_id(void);                          /* id di questo pannello, 1..PANELS_MAX */
bool panels_set_id(int id);
void panels_set_demand(bool demand);          /* richiesta di questo pannello */
bool panels_any_demand(void);                 /* almeno un pannello attivo chiede calore */
void panels_set_enabled(int id, bool enabled);
void panels_get(int id, panel_info_t *out);
bool panels_id_conflict(void);                /* un altro pannello usa lo stesso id */
