#include "remote.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bme280.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "nvs.h"
#include "panels.h"
#include "thermostat.h"

static const char *TAG = "remote";

enum { V_STATUS, V_TEMP, V_HUM, V_SETPOINT, V_MODE, V_PROGRAM, V_HEATING, V_DEMAND, V_ACTION, V_PRESSURE, V_PANEL1, V_PANEL2, V_COUNT };
static const char *const TOPIC[V_COUNT] = {"status", "temperature", "humidity", "setpoint", "mode", "program", "heating", "demand", "action", "pressure", "panel1", "panel2"};
static const char *const PROGRAM[] = {"off", "p1", "p2", "manual"};

static SemaphoreHandle_t s_lock;
static char s_name[REMOTE_NAME_MAX];      /* vuoto = predefinito */
static remote_mqtt_t s_cfg = {.port = 1883};
static char s_prefix[REMOTE_PREFIX_MAX];  /* vuoto = "sveglia" */
static volatile bool s_connected, s_republish, s_reconfigure = true;

/* usati solo dal task remote e dal task MQTT del client corrente */
static esp_mqtt_client_handle_t s_client;
static char s_base[REMOTE_PREFIX_MAX + REMOTE_NAME_MAX];
static char s_client_name[REMOTE_NAME_MAX];
static remote_mqtt_t s_active;
static char s_sent[V_COUNT][16];

void remote_get_name(char *out, size_t len)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_name[0]) snprintf(out, len, "%s", s_name);
    else if (panels_id() > 1) snprintf(out, len, "sveglia-%d", panels_id());
    else snprintf(out, len, "sveglia");
    xSemaphoreGive(s_lock);
}

bool remote_set_name(const char *name)
{
    char n[REMOTE_NAME_MAX];
    size_t len = strlen(name);
    if (len >= sizeof(n)) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c == ' ' || c == '_') c = '-';
        c = (unsigned char)tolower(c);
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
        n[i] = (char)c;
    }
    n[len] = 0;
    if (len && (n[0] == '-' || n[len - 1] == '-')) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_name, n, len + 1);
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "name", n);
        nvs_commit(h);
        nvs_close(h);
    }
    s_reconfigure = true;
    return true;
}

void remote_get_mqtt(remote_mqtt_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_cfg;
    xSemaphoreGive(s_lock);
}

bool remote_set_mqtt(const remote_mqtt_t *c)
{
    if (!c->port) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = *c;
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "mqtt", c, sizeof(*c));
        nvs_commit(h);
        nvs_close(h);
    }
    s_reconfigure = true;
    return true;
}

bool remote_mqtt_connected(void) { return s_connected; }

void remote_get_prefix(char *out, size_t len)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(out, len, "%s", s_prefix[0] ? s_prefix : "sveglia");
    xSemaphoreGive(s_lock);
}

bool remote_set_prefix(const char *prefix)
{
    size_t len = strlen(prefix);
    if (len >= REMOTE_PREFIX_MAX) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)prefix[i];
        if (!(isalnum(c) || c == '-' || c == '_' || c == '/')) return false;
    }
    if (len && (prefix[0] == '/' || prefix[len - 1] == '/' || strstr(prefix, "//"))) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_prefix, prefix, len + 1);
    xSemaphoreGive(s_lock);
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "prefix", prefix);
        nvs_commit(h);
        nvs_close(h);
    }
    s_reconfigure = true;
    return true;
}

/* ---------- comandi ---------- */

static const char *mode_name(const th_status_t *st)
{
    if (st->m2 == TH_M2_FIXED) return "heat";
    if (st->m2 == TH_M2_P1 || st->m2 == TH_M2_P2) return "auto";
    return st->m1 == TH_M1_ON ? "heat" : st->m1 == TH_M1_WEEKLY ? "auto" : "off";
}

static void command(const char *what, const char *value)
{
    ESP_LOGI(TAG, "comando %s = %s", what, value);
    if (strcmp(what, "setpoint") == 0) {
        char *end;
        float v = strtof(value, &end);
        if (end != value && v >= 5 && v <= 30) thermostat_set_setpoint((int16_t)(v * 10 + 0.5f));
    } else if (strcmp(what, "mode") == 0) {
        th_status_t st;
        thermostat_get_status(&st);
        if (strcasecmp(value, mode_name(&st)) == 0) return;   /* gia' cosi': non disfare P1/P2/Manuale */
        th_mode1_t m;
        if (strcasecmp(value, "off") == 0) m = TH_M1_OFF;
        else if (strcasecmp(value, "heat") == 0 || strcasecmp(value, "on") == 0) m = TH_M1_ON;
        else if (strcasecmp(value, "auto") == 0) m = TH_M1_WEEKLY;
        else return;
        thermostat_set_mode2(TH_M2_OFF);
        thermostat_set_mode1(m);
    } else if (strcmp(what, "panel1") == 0 || strcmp(what, "panel2") == 0) {
        /* attiva/disattiva un pannello: lo stato e' sincronizzato tra tutte le schede */
        bool on = strcasecmp(value, "ON") == 0;
        if (on || strcasecmp(value, "OFF") == 0) panels_set_enabled(what[5] - '0', on);
    } else if (strcmp(what, "program") == 0) {
        for (int i = 0; i < 4; i++) {
            if (strcasecmp(value, PROGRAM[i]) == 0) thermostat_set_mode2((th_mode2_t)i);
        }
    }
}

static void on_message(const esp_mqtt_event_handle_t e)
{
    /* un comando retained rimasto sul broker si ripeterebbe a ogni riconnessione */
    if (e->retain || e->current_data_offset != 0 || e->data_len != e->total_data_len) return;
    size_t base = strlen(s_base);
    if (e->topic_len <= (int)base + 1 || strncmp(e->topic, s_base, base) != 0) return;
    char rest[24], value[16];
    int n = e->topic_len - (int)base - 1;
    if (n >= (int)sizeof(rest) || e->data_len >= (int)sizeof(value)) return;
    memcpy(rest, e->topic + base + 1, n);
    rest[n] = 0;
    memcpy(value, e->data, e->data_len);
    value[e->data_len] = 0;
    char *slash = strchr(rest, '/');
    if (!slash || strcmp(slash, "/set") != 0) return;
    *slash = 0;
    command(rest, value);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = data;
    if (id == MQTT_EVENT_CONNECTED) {
        char t[96];
        snprintf(t, sizeof(t), "%s/+/set", s_base);
        esp_mqtt_client_subscribe(e->client, t, 1);
        s_republish = true;
        s_connected = true;
        ESP_LOGI(TAG, "MQTT connesso, topic %s", s_base);
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        s_connected = false;
    } else if (id == MQTT_EVENT_DATA) {
        on_message(e);
    }
}

/* ---------- client e pubblicazione ---------- */

static void publish(int i, const char *value)
{
    char t[96];
    snprintf(t, sizeof(t), "%s/%s", s_base, TOPIC[i]);
    if (esp_mqtt_client_publish(s_client, t, value, 0, 1, 1) >= 0) snprintf(s_sent[i], sizeof(s_sent[i]), "%s", value);
}

static void client_stop(void)
{
    if (!s_client) return;
    if (s_connected) publish(V_STATUS, "offline");
    esp_mqtt_client_stop(s_client);
    esp_mqtt_client_destroy(s_client);
    s_client = NULL;
    s_connected = false;
}

static void client_start(void)
{
    remote_get_mqtt(&s_active);
    remote_get_name(s_client_name, sizeof(s_client_name));
    if (!s_active.host[0]) return;
    char prefix[REMOTE_PREFIX_MAX];
    remote_get_prefix(prefix, sizeof(prefix));
    snprintf(s_base, sizeof(s_base), "%s/%s", prefix, s_client_name);
    static char will[96];
    snprintf(will, sizeof(will), "%s/status", s_base);
    esp_mqtt_client_config_t c = {
        .broker.address = {.hostname = s_active.host, .port = s_active.port, .transport = MQTT_TRANSPORT_OVER_TCP},
        .credentials = {.client_id = s_client_name,
                        .username = s_active.user[0] ? s_active.user : NULL,
                        .authentication.password = s_active.pass[0] ? s_active.pass : NULL},
        .session.last_will = {.topic = will, .msg = "offline", .qos = 1, .retain = 1},
    };
    s_client = esp_mqtt_client_init(&c);
    if (!s_client) return;
    esp_mqtt_client_register_event(s_client, MQTT_EVENT_ANY, on_event, NULL);
    if (esp_mqtt_client_start(s_client) != ESP_OK) {
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
    }
}

/* ---------- MQTT Discovery (formato Home Assistant, letto anche da openHAB) ---------- */

static char s_uid[20];   /* dal MAC: rinominando il dispositivo non ne nasce uno doppio */

static void add_topic(cJSON *o, const char *key, const char *leaf)
{
    char t[96];
    snprintf(t, sizeof(t), "%s/%s", s_base, leaf);
    cJSON_AddStringToObject(o, key, t);
}

static cJSON *config_new(const char *name, const char *object)
{
    cJSON *o = cJSON_CreateObject();
    char id[40];
    snprintf(id, sizeof(id), "%s_%s", s_uid, object);
    cJSON_AddStringToObject(o, "name", name);
    cJSON_AddStringToObject(o, "unique_id", id);
    add_topic(o, "availability_topic", "status");
    cJSON *dev = cJSON_AddObjectToObject(o, "device");
    cJSON *ids = cJSON_AddArrayToObject(dev, "identifiers");
    cJSON_AddItemToArray(ids, cJSON_CreateString(s_uid));
    cJSON_AddStringToObject(dev, "name", s_client_name);
    cJSON_AddStringToObject(dev, "manufacturer", "SvegliaEsp");
    cJSON_AddStringToObject(dev, "model", "WT32-SC01-PLUS");
    cJSON_AddStringToObject(dev, "sw_version", esp_app_get_description()->version);
    return o;
}

static void config_send(const char *component, const char *object, cJSON *o)
{
    char t[96];
    snprintf(t, sizeof(t), "homeassistant/%s/%s/%s/config", component, s_uid, object);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!s) return;
    esp_mqtt_client_publish(s_client, t, s, 0, 1, 1);
    free(s);
}

static void add_list(cJSON *o, const char *key, const char *const *items, int n)
{
    cJSON_AddItemToObject(o, key, cJSON_CreateStringArray(items, n));
}

static void publish_discovery(void)
{
    static const char *const modes[] = {"off", "heat", "auto"};
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_uid, sizeof(s_uid), "sveglia_%02x%02x%02x", mac[3], mac[4], mac[5]);

    cJSON *o = config_new("Termostato", "climate");
    add_topic(o, "current_temperature_topic", "temperature");
    add_topic(o, "current_humidity_topic", "humidity");
    add_topic(o, "temperature_state_topic", "setpoint");
    add_topic(o, "temperature_command_topic", "setpoint/set");
    add_topic(o, "mode_state_topic", "mode");
    add_topic(o, "mode_command_topic", "mode/set");
    add_topic(o, "action_topic", "action");
    add_list(o, "modes", modes, 3);
    cJSON_AddNumberToObject(o, "min_temp", 5);
    cJSON_AddNumberToObject(o, "max_temp", 30);
    cJSON_AddNumberToObject(o, "temp_step", 0.5);
    cJSON_AddStringToObject(o, "temperature_unit", "C");
    config_send("climate", "climate", o);

    o = config_new("Temperatura", "temperature");
    add_topic(o, "state_topic", "temperature");
    cJSON_AddStringToObject(o, "device_class", "temperature");
    cJSON_AddStringToObject(o, "unit_of_measurement", "°C");
    config_send("sensor", "temperature", o);

    o = config_new("Umidita", "humidity");
    add_topic(o, "state_topic", "humidity");
    cJSON_AddStringToObject(o, "device_class", "humidity");
    cJSON_AddStringToObject(o, "unit_of_measurement", "%");
    config_send("sensor", "humidity", o);

    o = config_new("Pressione", "pressure");
    add_topic(o, "state_topic", "pressure");
    cJSON_AddStringToObject(o, "device_class", "atmospheric_pressure");
    cJSON_AddStringToObject(o, "unit_of_measurement", "hPa");
    config_send("sensor", "pressure", o);

    o = config_new("Riscaldamento", "heating");
    add_topic(o, "state_topic", "heating");
    cJSON_AddStringToObject(o, "payload_on", "ON");
    cJSON_AddStringToObject(o, "payload_off", "OFF");
    config_send("binary_sensor", "heating", o);

    for (int i = 1; i <= 2; i++) {
        char title[16], leaf[8], cmd[16];
        snprintf(title, sizeof(title), "Display %d", i);
        snprintf(leaf, sizeof(leaf), "panel%d", i);
        snprintf(cmd, sizeof(cmd), "panel%d/set", i);
        o = config_new(title, leaf);
        add_topic(o, "state_topic", leaf);
        add_topic(o, "command_topic", cmd);
        cJSON_AddStringToObject(o, "payload_on", "ON");
        cJSON_AddStringToObject(o, "payload_off", "OFF");
        config_send("switch", leaf, o);
    }

    o = config_new("Programma", "program");
    add_topic(o, "state_topic", "program");
    add_topic(o, "command_topic", "program/set");
    add_list(o, "options", PROGRAM, 4);
    config_send("select", "program", o);
}

static void publish_changes(void)
{
    if (s_republish) {
        s_republish = false;
        memset(s_sent, 0, sizeof(s_sent));
        publish_discovery();
    }
    th_status_t st;
    thermostat_get_status(&st);
    char v[V_COUNT][16] = {0};
    snprintf(v[V_STATUS], 16, "online");
    float t, h, p;
    if (st.temp_ok) snprintf(v[V_TEMP], 16, "%.1f", st.temp / 10.0f);
    if (bme280_get(&t, &h, &p)) {
        snprintf(v[V_HUM], 16, "%d", (int)(h + 0.5f));
        snprintf(v[V_PRESSURE], 16, "%d", (int)(p + 0.5f));   /* hPa */
    }
    snprintf(v[V_SETPOINT], 16, "%.1f", st.setpoint / 10.0f);
    snprintf(v[V_MODE], 16, "%s", mode_name(&st));
    snprintf(v[V_PROGRAM], 16, "%s", PROGRAM[st.m2]);
    snprintf(v[V_HEATING], 16, "%s", st.heating ? "ON" : "OFF");
    snprintf(v[V_DEMAND], 16, "%s", st.demand ? "ON" : "OFF");
    snprintf(v[V_ACTION], 16, "%s", st.heating ? "heating" : st.enabled ? "idle" : "off");
    for (int i = 0; i < 2; i++) {
        panel_info_t pi;
        panels_get(i + 1, &pi);
        snprintf(v[V_PANEL1 + i], 16, "%s", pi.enabled ? "ON" : "OFF");
    }
    for (int i = 0; i < V_COUNT; i++) {
        if (v[i][0] && strcmp(v[i], s_sent[i]) != 0) publish(i, v[i]);
    }
}

static void remote_task(void *arg)
{
    for (;;) {
        char name[REMOTE_NAME_MAX];
        remote_get_name(name, sizeof(name));
        if (s_reconfigure || (s_client && strcmp(name, s_client_name) != 0)) {
            s_reconfigure = false;
            client_stop();
            client_start();
        }
        if (s_client && s_connected) publish_changes();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

esp_err_t remote_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    nvs_handle_t h;
    if (nvs_open("remote", NVS_READONLY, &h) == ESP_OK) {
        size_t sz = sizeof(s_name);
        if (nvs_get_str(h, "name", s_name, &sz) != ESP_OK) s_name[0] = 0;
        remote_mqtt_t c;
        sz = sizeof(c);
        if (nvs_get_blob(h, "mqtt", &c, &sz) == ESP_OK && sz == sizeof(c)) s_cfg = c;
        sz = sizeof(s_prefix);
        if (nvs_get_str(h, "prefix", s_prefix, &sz) != ESP_OK) s_prefix[0] = 0;
        nvs_close(h);
    }
    char name[REMOTE_NAME_MAX];
    remote_get_name(name, sizeof(name));
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta) esp_netif_set_hostname(sta, name);
    return xTaskCreate(remote_task, "remote", 4096, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
