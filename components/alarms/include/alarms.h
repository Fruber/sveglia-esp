#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "esp_err.h"

#define ALARMS_MAX           5
#define ALARM_SNOOZE_MIN     9
#define ALARM_MAX_RING_MIN   30
#define ALARM_NAME_MAX       32
#define ALARM_TARGET_MAX     160

#define ALARM_SRC_RADIO      0   /* target = URL dello stream */
#define ALARM_SRC_FILE       1   /* target = nome del file in /sdcard/mp3 */

typedef struct {
    bool enabled;
    uint8_t hour, minute;
    uint8_t days;                 /* bit0 = lunedi' ... bit6 = domenica; 0 = una volta sola */
    uint8_t volume;               /* 0..100 */
    uint8_t source;               /* ALARM_SRC_* */
    char name[ALARM_NAME_MAX];    /* nome mostrato (stazione o file) */
    char target[ALARM_TARGET_MAX];
} alarm_t;

typedef enum { ALARM_IDLE, ALARM_RINGING, ALARM_SNOOZED } alarm_state_t;

/* Carica le sveglie da NVS e avvia il task di controllo. Richiede audio, radios e media gia' inizializzati. */
esp_err_t alarms_init(void);

bool alarms_get(int index, alarm_t *out);
/* Valida e salva. ESP_ERR_INVALID_ARG se i campi non sono validi,
 * ESP_ERR_INVALID_STATE se la sveglia e' attiva ma senza sorgente. */
esp_err_t alarms_set(int index, const alarm_t *a);

/* Prossima sveglia attiva dopo adesso: `when` = istante, `index` = quale. false se non ce ne sono. */
bool alarms_next(time_t *when, int *index);

alarm_state_t alarms_state(void);
int alarms_ringing_index(void);   /* sveglia in corso o in snooze, -1 se nessuna */
void alarms_snooze(void);         /* ferma l'audio e riprende dopo ALARM_SNOOZE_MIN minuti */
int alarms_snooze_remaining(void);   /* secondi alla ripresa durante lo snooze, 0 altrimenti */
void alarms_dismiss(void);        /* ferma la sveglia */
