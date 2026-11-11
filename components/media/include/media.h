#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

/* File MP3 nella cartella /sdcard/mp3. Gli altri file sulla scheda non vengono toccati. */
#define MEDIA_DIR        "/sdcard/mp3"
#define MEDIA_NAME_MAX   64
#define MEDIA_MAX_FILES  100

typedef struct {
    char name[MEDIA_NAME_MAX];
    uint32_t size;
} media_file_t;

/* Crea la cartella se manca (richiede la SD montata) */
esp_err_t media_init(void);

/* Nome valido: solo ASCII stampabile, niente / \ : * ? " < > |, non inizia con '.', termina con .mp3 */
bool media_name_valid(const char *name);

/* Elenco ordinato dei .mp3; ritorna il numero di file (0 se la SD manca) */
int media_list(media_file_t *out, int max);

void media_path(const char *name, char *buf, size_t len);       /* percorso completo */
void media_tmp_path(const char *name, char *buf, size_t len);   /* file temporaneo per l'upload */
esp_err_t media_upload_commit(const char *name);                /* tmp -> definitivo (sovrascrive) */
esp_err_t media_delete(const char *name);
