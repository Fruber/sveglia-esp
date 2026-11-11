#pragma once
#include "esp_err.h"

/* Server web (porta 80) + mDNS "sveglia.local": gestione file MP3, radio e LED. Da chiamare dopo net_init(). */
esp_err_t web_start(void);
