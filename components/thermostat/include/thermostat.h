#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* Cronotermostato per il solo riscaldamento.
 *
 * Selettore 1 (base):   Off / Settimanale / On (On = livello Alta sempre).
 * Selettore 2 (priorita'): Off / P1 / P2 / T.fissa. Se non e' Off, vince sul primo.
 *   - P1 e P2 sono due giornate-tipo; si disattivano a fine giornata (mezzanotte) e si torna al selettore 1.
 *   - T.fissa usa il suo setpoint e si disattiva dopo `fixed_minutes` (0 = mai).
 * Il setpoint e' quello che governa l'uscita: si ricalcola quando cambia il livello della sorgente attiva
 * (cambio mezzora nel calendario) o un selettore/impostazione, ma si puo' correggere a mano nel frattempo.
 * Le temperature sono in decimi di grado (215 = 21,5 C). */

typedef enum { TH_M1_OFF, TH_M1_WEEKLY, TH_M1_ON } th_mode1_t;
typedef enum { TH_M2_OFF, TH_M2_P1, TH_M2_P2, TH_M2_FIXED } th_mode2_t;
typedef enum { TH_FROST = 0, TH_LOW = 1, TH_HIGH = 2 } th_level_t;

#define TH_SLOTS 48          /* mezzore di una giornata */
#define TH_PROG_P1 7         /* indici dei profili: 0..6 = lunedi'..domenica, 7 = P1, 8 = P2 */
#define TH_PROG_P2 8
#define TH_PROGS 9

typedef struct {
    int16_t t_high, t_low, t_frost;   /* livelli di temperatura */
    int16_t fixed_sp;                 /* setpoint della T.fissa */
    uint16_t fixed_minutes;           /* durata della T.fissa, 0 = non si disattiva */
    int8_t offset;                    /* correzione della sonda, -50..50 */
    uint8_t hyst;                     /* isteresi, 1..20 */
    int8_t heat_gpio;                 /* uscita del relay, -1 = nessuna */
    bool heat_active_high;
    uint8_t min_cycle;                /* minuti minimi di accensione e di spegnimento, 0..30 */
} th_config_t;

typedef struct {
    th_mode1_t m1;
    th_mode2_t m2;
    int16_t setpoint;
    int16_t temp;                     /* temperatura misurata (valida solo se temp_ok) */
    bool temp_ok;
    bool heating;                     /* stato dell'uscita: almeno un pannello attivo chiede calore (uguale per tutti) */
    bool demand;                      /* richiesta di questo pannello */
    bool enabled;                     /* false con entrambi i selettori su Off */
    int slot;                         /* mezzora corrente 0..47, -1 se l'ora non e' valida */
    int level;                        /* livello della sorgente attiva (th_level_t) o -1 se non c'e' un profilo */
    uint32_t fixed_left_s;            /* secondi rimasti alla T.fissa; 0xFFFFFFFF = senza scadenza */
    char desc[32];                    /* descrizione della sorgente attiva, es. "Settimanale: Alta" */
} th_status_t;

esp_err_t thermostat_init(void);
void thermostat_get_status(th_status_t *out);
void thermostat_get_config(th_config_t *out);
esp_err_t thermostat_set_config(const th_config_t *c);   /* valida; ESP_ERR_INVALID_ARG se fuori range */

void thermostat_set_mode1(th_mode1_t m);
void thermostat_set_mode2(th_mode2_t m);
void thermostat_set_setpoint(int16_t tenths);   /* correzione manuale; con T.fissa attiva diventa anche il suo setpoint */

/* profili: prog 0..8; ogni mezzora e' un th_level_t */
bool thermostat_get_profile(int prog, uint8_t out[TH_SLOTS]);
esp_err_t thermostat_set_profile(int prog, const uint8_t in[TH_SLOTS]);
/* profilo della sorgente attiva per il grafico a barre: 0..2, oppure 255 se non c'e' un profilo */
void thermostat_active_profile(uint8_t out[TH_SLOTS]);
