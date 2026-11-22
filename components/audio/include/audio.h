#pragma once
#include "esp_err.h"

typedef enum {
    AUDIO_IDLE,
    AUDIO_CONNECTING,
    AUDIO_BUFFERING,
    AUDIO_PLAYING,
    AUDIO_ERROR,
} audio_state_t;

/* Uscita I2S (pin in board.h) + task di controllo. Va chiamata una volta all'avvio. */
esp_err_t audio_init(void);

/* Avvio/arresto asincroni (non bloccano il chiamante): vince sempre l'ultimo comando. */
esp_err_t audio_play_url(const char *url);    /* stream MP3 http/https */
esp_err_t audio_play_file(const char *path);  /* file MP3, es. /sdcard/suoneria.mp3 */
void audio_stop(void);

void audio_set_volume(int percent);           /* 0..100 */
int audio_get_volume(void);
audio_state_t audio_get_state(void);
const char *audio_current_source(void);       /* URL o percorso in riproduzione, NULL se fermo */

/* Tre brevi bip (per timer e simili), solo se non c'e' audio in riproduzione. Asincrono. */
void audio_beep(void);
