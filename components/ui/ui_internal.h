#pragma once
/* Funzioni condivise tra ui.c e ui_alarm.c (non fanno parte dell'API pubblica del componente) */
#include <stdbool.h>
#include <stddef.h>
#include "lvgl.h"

lv_obj_t *ui_new_page(void);   /* pagina nera, non scrollabile, senza scrollbar */
lv_obj_t *ui_new_label(lv_obj_t *parent, const char *txt, const lv_font_t *font, lv_color_t col);
void ui_add_title(lv_obj_t *page, const char *title);   /* titolo centrato in alto */
/* barra dei richiami (Home, Radio, LED, Sveglie, Timer, Impostazioni) in basso; `active` = pagina corrente (icona verde) */
void ui_nav_add(lv_obj_t *page, int active);
lv_obj_t *ui_main_page(void);

/* pagine delle sveglie: `list_page` e' la pagina raggiunta dal pulsante Sveglia della principale */
void ui_alarm_build(lv_obj_t *list_page);
void ui_alarm_tick(void);   /* una volta al secondo: mostra/nasconde la pagina "sveglia in corso" */

/* pagina di inattivita' (ora grande, data, prossima sveglia) e controllo della luminosita' */
void ui_idle_build(void);

/* pagina Impostazioni (inattivita', luminosita' ridotta e fascia oraria) */
void ui_settings_build(lv_obj_t *page);

/* pagina Termostato (con le sotto-pagine Impostazioni e Calendario) */
void ui_thermo_build(lv_obj_t *page);
bool ui_thermo_is_active(void);   /* e' visibile una delle pagine del termostato */

/* fiamma di stato del riscaldamento: nascosta con il primo selettore su Off, grigia se spento, rossa se acceso */
lv_obj_t *ui_thermo_flame_create(lv_obj_t *page, lv_align_t align, int x, int y);
void ui_thermo_flame_update(lv_obj_t *flame);

/* pagina Timer: cronometro a sinistra, conto alla rovescia a destra */
void ui_timer_build(lv_obj_t *page);
/* testo "Crono mm:ss   Timer mm:ss" con cio' che e' attivo (in corso o in pausa); false se niente e' attivo */
bool ui_timer_summary(char *buf, size_t len);
