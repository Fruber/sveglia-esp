#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* Identita' in rete e collegamento MQTT (openHAB).
 *
 * Il nome vale per mDNS (<nome>.local), DHCP e topic MQTT; se non impostato e' "sveglia" per il pannello 1
 * e "sveglia-N" per gli altri.
 *
 * Topic, sotto <prefisso>/<nome>/ (prefisso impostabile, predefinito "sveglia"; stati "retained"):
 *   status (online/offline), temperature, humidity, pressure (hPa), setpoint, mode (off/heat/auto),
 *   program (off/p1/p2/manual), panel1 e panel2 (ON = attivo, comandabili), heating (rele': ON/OFF), demand (richiesta di questo pannello), action (heating/idle/off)
 * A ogni connessione pubblica le configurazioni "MQTT Discovery" sotto homeassistant/, con cui openHAB
 * (binding Home Assistant) trova il dispositivo da solo.
 * Comandi: setpoint/set, mode/set, program/set (i messaggi retained vengono ignorati). */

#define REMOTE_NAME_MAX 32
#define REMOTE_PREFIX_MAX 32

typedef struct {
    char host[64];    /* vuoto = MQTT disattivato */
    uint16_t port;
    char user[32];
    char pass[64];
} remote_mqtt_t;

esp_err_t remote_init(void);                        /* dopo net_init e thermostat_init */
void remote_get_name(char *out, size_t len);
bool remote_set_name(const char *name);             /* "" = predefinito; false se non valido */
void remote_get_mqtt(remote_mqtt_t *out);
bool remote_set_mqtt(const remote_mqtt_t *cfg);
bool remote_mqtt_connected(void);
void remote_get_prefix(char *out, size_t len);
bool remote_set_prefix(const char *prefix);        /* "" = predefinito; lettere, numeri, - _ e / */
