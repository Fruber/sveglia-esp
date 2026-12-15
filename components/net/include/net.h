#pragma once
#include <stdbool.h>
#include "esp_err.h"

/*
 * WiFi STA + SNTP. Primo avvio (o dopo net_reset_provisioning): provisioning SoftAP con
 * l'app "ESP SoftAP Prov" (rete SVEGLIA_xxxxxx, sicurezza 1 con PoP). Le credenziali restano
 * nella memoria WiFi; agli avvii successivi si connette da sola.
 */
esp_err_t net_init(void);
void net_reset_provisioning(void);          /* cancella il WiFi salvato e riavvia */
bool net_is_connected(void);
bool net_prov_active(void);                 /* true mentre attende il provisioning */
const char *net_prov_service_name(void);    /* nome della rete SoftAP */
const char *net_prov_pop(void);             /* proof of possession */
bool net_time_valid(void);
/* indirizzo IP e potenza del segnale (dBm) della rete a cui si e' connessi; false se non connesso */
bool net_get_link(char *ip, size_t len, int *rssi);
bool net_time_synced(void);                 /* true se l'ora e' arrivata da internet (NTP) */
/* imposta data e ora locali a mano (senza connessione); false se i valori non sono validi.
 * Senza batteria tampone l'ora si perde allo spegnimento; se torna internet l'NTP la sovrascrive. */
bool net_set_time(int year, int month, int day, int hour, int minute);
