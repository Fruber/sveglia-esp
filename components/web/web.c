#include "web.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "alarms.h"
#include "bme280.h"
#include "net.h"
#include "panels.h"
#include "thermostat.h"
#include "audio.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led.h"
#include "mdns.h"
#include "media.h"
#include "radios.h"
#include "remote.h"
#include "settings.h"
#include "sdcard.h"

static const char *TAG = "web";

#define UPLOAD_MAX_BYTES (64u * 1024 * 1024)
#define UPLOAD_CHUNK     4096

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

/* ---------- utilita' ---------- */

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (s[0] == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[3] = {s[1], s[2], 0};
            *o++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *o++ = *s;
        }
    }
    *o = 0;
}

static bool query_param(httpd_req_t *req, const char *key, char *out, size_t len)
{
    char q[160];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) return false;
    if (httpd_query_key_value(q, key, out, len) != ESP_OK) return false;
    url_decode(out);
    return true;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *root)
{
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!s) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "memoria");
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_sendstr(req, s);
    free(s);
    return err;
}

static esp_err_t send_ok(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

/* legge un body JSON piccolo; ritorna NULL se assente o non valido */
static cJSON *read_json_body(httpd_req_t *req)
{
    if (req->content_len == 0 || req->content_len > 1024) return NULL;
    char buf[1025];
    int got = 0;
    while (got < (int)req->content_len) {
        int n = httpd_req_recv(req, buf + got, req->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return NULL;
        got += n;
    }
    buf[got] = 0;
    return cJSON_Parse(buf);
}

/* ---------- pagina ---------- */

static esp_err_t index_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, index_html_start, index_html_end - index_html_start);
}

/* ---------- file MP3 ---------- */

static esp_err_t files_get(httpd_req_t *req)
{
    media_file_t *list = malloc(sizeof(media_file_t) * MEDIA_MAX_FILES);
    if (!list) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "memoria");
    int n = media_list(list, MEDIA_MAX_FILES);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "mounted", sdcard_is_mounted());
    cJSON *arr = cJSON_AddArrayToObject(root, "files");
    for (int i = 0; i < n; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", list[i].name);
        cJSON_AddNumberToObject(o, "size", list[i].size);
        cJSON_AddItemToArray(arr, o);
    }
    free(list);
    return send_json(req, root);
}

/* se il file e' in riproduzione lo ferma, cosi' non resta aperto */
static void stop_if_playing(const char *name)
{
    char path[MEDIA_NAME_MAX + sizeof(MEDIA_DIR) + 2];
    media_path(name, path, sizeof(path));
    const char *cur = audio_current_source();
    if (cur && strcmp(cur, path) == 0) {
        audio_stop();
        vTaskDelay(pdMS_TO_TICKS(400));
    }
}

static esp_err_t files_post(httpd_req_t *req)
{
    char name[MEDIA_NAME_MAX + 8];
    if (!sdcard_is_mounted()) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "microSD non disponibile");
    if (!query_param(req, "name", name, sizeof(name)) || !media_name_valid(name)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "nome file non valido");
    }
    size_t total = req->content_len;
    if (total == 0 || total > UPLOAD_MAX_BYTES) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "dimensione non valida (max 64 MB)");
    }

    stop_if_playing(name);

    char tmp[MEDIA_NAME_MAX + sizeof(MEDIA_DIR) + 8];
    media_tmp_path(name, tmp, sizeof(tmp));
    FILE *f = fopen(tmp, "wb");
    char *buf = malloc(UPLOAD_CHUNK);
    if (!f || !buf) {
        if (f) { fclose(f); unlink(tmp); }
        free(buf);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "impossibile creare il file");
    }

    size_t remaining = total;
    bool ok = true;
    int timeouts = 0;
    while (remaining > 0) {
        int n = httpd_req_recv(req, buf, remaining < UPLOAD_CHUNK ? remaining : UPLOAD_CHUNK);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > 5) { ok = false; break; }
            continue;
        }
        if (n <= 0) { ok = false; break; }
        timeouts = 0;
        if (fwrite(buf, 1, n, f) != (size_t)n) { ok = false; break; }
        remaining -= n;
    }
    free(buf);
    if (fclose(f) != 0) ok = false;

    if (!ok || media_upload_commit(name) != ESP_OK) {
        unlink(tmp);
        ESP_LOGW(TAG, "upload di %s fallito", name);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "scrittura fallita (scheda piena?)");
    }
    ESP_LOGI(TAG, "caricato %s (%u byte)", name, (unsigned)total);
    return send_ok(req);
}

static esp_err_t files_delete(httpd_req_t *req)
{
    char name[MEDIA_NAME_MAX + 8];
    if (!query_param(req, "name", name, sizeof(name)) || !media_name_valid(name)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "nome file non valido");
    }
    stop_if_playing(name);
    if (media_delete(name) != ESP_OK) return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "file non trovato");
    ESP_LOGI(TAG, "eliminato %s", name);
    return send_ok(req);
}

/* ---------- radio ---------- */

static esp_err_t radios_get_h(httpd_req_t *req)
{
    cJSON *arr = cJSON_CreateArray();
    radio_t r;
    for (int i = 0, n = radios_count(); i < n; i++) {
        if (!radios_get(i, &r)) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", r.name);
        cJSON_AddStringToObject(o, "url", r.url);
        cJSON_AddItemToArray(arr, o);
    }
    return send_json(req, arr);
}

static esp_err_t radios_post_h(httpd_req_t *req)
{
    cJSON *j = read_json_body(req);
    cJSON *name = j ? cJSON_GetObjectItem(j, "name") : NULL;
    cJSON *url = j ? cJSON_GetObjectItem(j, "url") : NULL;
    esp_err_t err = (cJSON_IsString(name) && cJSON_IsString(url))
                        ? radios_add(name->valuestring, url->valuestring) : ESP_ERR_INVALID_ARG;
    cJSON_Delete(j);
    if (err == ESP_ERR_NO_MEM) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "lista piena");
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "nome o URL non validi (serve http:// o https://)");
    return send_ok(req);
}

static esp_err_t radios_delete_h(httpd_req_t *req)
{
    char v[8];
    if (!query_param(req, "i", v, sizeof(v)) || radios_remove(atoi(v)) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "stazione non trovata");
    }
    return send_ok(req);
}

/* ---------- LED ---------- */

static esp_err_t led_get_h(httpd_req_t *req)
{
    uint8_t r, g, b;
    led_get_color(&r, &g, &b);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "r", r);
    cJSON_AddNumberToObject(o, "g", g);
    cJSON_AddNumberToObject(o, "b", b);
    cJSON_AddBoolToObject(o, "on", led_is_enabled());
    return send_json(req, o);
}

static uint8_t clamp8(const cJSON *v, uint8_t def)
{
    if (!cJSON_IsNumber(v)) return def;
    int x = (int)v->valuedouble;
    return x < 0 ? 0 : x > 255 ? 255 : (uint8_t)x;
}

static esp_err_t led_post_h(httpd_req_t *req)
{
    cJSON *j = read_json_body(req);
    if (!j) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "JSON non valido");
    uint8_t r, g, b;
    led_get_color(&r, &g, &b);
    led_set_color(clamp8(cJSON_GetObjectItem(j, "r"), r), clamp8(cJSON_GetObjectItem(j, "g"), g),
                  clamp8(cJSON_GetObjectItem(j, "b"), b));
    cJSON *on = cJSON_GetObjectItem(j, "on");
    if (cJSON_IsBool(on)) led_set_enabled(cJSON_IsTrue(on));
    cJSON_Delete(j);
    return send_ok(req);
}

/* ---------- sveglie ---------- */

static esp_err_t alarms_get_h(httpd_req_t *req)
{
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < ALARMS_MAX; i++) {
        alarm_t a;
        if (!alarms_get(i, &a)) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "i", i);
        cJSON_AddBoolToObject(o, "enabled", a.enabled);
        cJSON_AddNumberToObject(o, "h", a.hour);
        cJSON_AddNumberToObject(o, "m", a.minute);
        cJSON_AddNumberToObject(o, "days", a.days);
        cJSON_AddNumberToObject(o, "volume", a.volume);
        cJSON_AddNumberToObject(o, "source", a.source);
        cJSON_AddStringToObject(o, "name", a.name);
        cJSON_AddItemToArray(arr, o);
    }
    return send_json(req, arr);
}

static int json_int(const cJSON *o, const char *key, int def)
{
    cJSON *v = cJSON_GetObjectItem(o, key);
    return cJSON_IsNumber(v) ? (int)v->valuedouble : def;
}

static esp_err_t alarms_post_h(httpd_req_t *req)
{
    cJSON *j = read_json_body(req);
    if (!j) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "JSON non valido");

    int i = json_int(j, "i", -1);
    alarm_t a;
    if (!alarms_get(i, &a)) {
        cJSON_Delete(j);
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "sveglia inesistente");
    }
    cJSON *en = cJSON_GetObjectItem(j, "enabled");
    if (cJSON_IsBool(en)) a.enabled = cJSON_IsTrue(en);

    int h = json_int(j, "h", a.hour), m = json_int(j, "m", a.minute);
    int days = json_int(j, "days", a.days), vol = json_int(j, "volume", a.volume);
    esp_err_t err = ESP_OK;
    if (h < 0 || h > 23 || m < 0 || m > 59 || days < 0 || days > 0x7F || vol < 0 || vol > 100) {
        err = ESP_ERR_INVALID_ARG;
    } else {
        a.hour = h; a.minute = m; a.days = days; a.volume = vol;
    }

    cJSON *radio = cJSON_GetObjectItem(j, "radio");
    cJSON *file = cJSON_GetObjectItem(j, "file");
    if (err == ESP_OK && cJSON_IsNumber(radio)) {
        radio_t r;
        if (radios_get((int)radio->valuedouble, &r)) {
            a.source = ALARM_SRC_RADIO;
            strlcpy(a.name, r.name, sizeof(a.name));
            strlcpy(a.target, r.url, sizeof(a.target));
        } else {
            err = ESP_ERR_INVALID_ARG;
        }
    } else if (err == ESP_OK && cJSON_IsString(file)) {
        if (media_name_valid(file->valuestring)) {
            a.source = ALARM_SRC_FILE;
            strlcpy(a.name, file->valuestring, sizeof(a.name));
            strlcpy(a.target, file->valuestring, sizeof(a.target));
        } else {
            err = ESP_ERR_INVALID_ARG;
        }
    }
    if (err == ESP_OK) err = alarms_set(i, &a);
    cJSON_Delete(j);

    if (err == ESP_ERR_INVALID_STATE) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "scegli una sorgente");
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "valori non validi");
    return send_ok(req);
}

/* ---------- termostato ---------- */

static cJSON *thermo_json(void)
{
    th_status_t st;
    th_config_t c;
    thermostat_get_status(&st);
    thermostat_get_config(&c);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "m1", st.m1);
    cJSON_AddNumberToObject(o, "m2", st.m2);
    cJSON_AddNumberToObject(o, "setpoint", st.setpoint / 10.0);
    cJSON_AddBoolToObject(o, "temp_ok", st.temp_ok);
    cJSON_AddNumberToObject(o, "temp", st.temp / 10.0);
    cJSON_AddBoolToObject(o, "heating", st.heating);
    cJSON_AddBoolToObject(o, "demand", st.demand);
    cJSON_AddNumberToObject(o, "panel_id", panels_id());
    cJSON_AddBoolToObject(o, "id_conflict", panels_id_conflict());
    cJSON *arr = cJSON_AddArrayToObject(o, "panels");
    for (int id = 1; id <= PANELS_MAX; id++) {
        panel_info_t pi;
        panels_get(id, &pi);
        cJSON *p = cJSON_CreateObject();
        cJSON_AddNumberToObject(p, "id", id);
        cJSON_AddBoolToObject(p, "online", pi.online);
        cJSON_AddBoolToObject(p, "demand", pi.demand);
        cJSON_AddBoolToObject(p, "enabled", pi.enabled);
        cJSON_AddItemToArray(arr, p);
    }
    cJSON_AddBoolToObject(o, "enabled", st.enabled);
    cJSON_AddNumberToObject(o, "slot", st.slot);
    cJSON_AddNumberToObject(o, "level", st.level);
    cJSON_AddNumberToObject(o, "fixed_left_min", st.fixed_left_s == 0xFFFFFFFFu ? -1 : (double)((st.fixed_left_s + 59) / 60));
    cJSON_AddStringToObject(o, "desc", st.desc);
    cJSON_AddNumberToObject(o, "t_high", c.t_high / 10.0);
    cJSON_AddNumberToObject(o, "t_low", c.t_low / 10.0);
    cJSON_AddNumberToObject(o, "t_frost", c.t_frost / 10.0);
    cJSON_AddNumberToObject(o, "fixed_sp", c.fixed_sp / 10.0);
    cJSON_AddNumberToObject(o, "fixed_minutes", c.fixed_minutes);
    cJSON_AddNumberToObject(o, "offset", c.offset / 10.0);
    cJSON_AddNumberToObject(o, "hyst", c.hyst / 10.0);
    cJSON_AddNumberToObject(o, "min_cycle", c.min_cycle);
    cJSON_AddNumberToObject(o, "heat_gpio", c.heat_gpio);
    cJSON_AddBoolToObject(o, "heat_active_high", c.heat_active_high);
    return o;
}

static esp_err_t thermo_get_h(httpd_req_t *req) { return send_json(req, thermo_json()); }

static bool tenths(const cJSON *v, int16_t *out)
{
    if (!cJSON_IsNumber(v)) return false;
    *out = (int16_t)(v->valuedouble * 10 + (v->valuedouble < 0 ? -0.5 : 0.5));
    return true;
}

static esp_err_t thermo_post_h(httpd_req_t *req)
{
    cJSON *j = read_json_body(req);
    if (!j) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "JSON non valido");
    esp_err_t err = ESP_OK;
    th_config_t c;
    thermostat_get_config(&c);
    bool cfg_changed = false;
    int16_t v;
    if (tenths(cJSON_GetObjectItem(j, "t_high"), &v)) { c.t_high = v; cfg_changed = true; }
    if (tenths(cJSON_GetObjectItem(j, "t_low"), &v)) { c.t_low = v; cfg_changed = true; }
    if (tenths(cJSON_GetObjectItem(j, "t_frost"), &v)) { c.t_frost = v; cfg_changed = true; }
    if (tenths(cJSON_GetObjectItem(j, "fixed_sp"), &v)) { c.fixed_sp = v; cfg_changed = true; }
    if (tenths(cJSON_GetObjectItem(j, "offset"), &v)) { c.offset = (int8_t)v; cfg_changed = true; }
    if (tenths(cJSON_GetObjectItem(j, "hyst"), &v)) { c.hyst = (uint8_t)v; cfg_changed = true; }
    cJSON *it = cJSON_GetObjectItem(j, "fixed_minutes");
    if (cJSON_IsNumber(it)) { c.fixed_minutes = (uint16_t)it->valuedouble; cfg_changed = true; }
    it = cJSON_GetObjectItem(j, "min_cycle");
    if (cJSON_IsNumber(it)) { c.min_cycle = (uint8_t)it->valuedouble; cfg_changed = true; }
    it = cJSON_GetObjectItem(j, "heat_gpio");
    if (cJSON_IsNumber(it)) { c.heat_gpio = (int8_t)it->valuedouble; cfg_changed = true; }
    it = cJSON_GetObjectItem(j, "heat_active_high");
    if (cJSON_IsBool(it)) { c.heat_active_high = cJSON_IsTrue(it); cfg_changed = true; }
    if (cfg_changed) err = thermostat_set_config(&c);
    it = cJSON_GetObjectItem(j, "panel_id");
    if (err == ESP_OK && cJSON_IsNumber(it) && !panels_set_id(it->valueint)) err = ESP_ERR_INVALID_ARG;
    it = cJSON_GetObjectItem(j, "panel");   /* {"id":2,"enabled":false} */
    if (err == ESP_OK && it) {
        const cJSON *pid = cJSON_GetObjectItem(it, "id"), *en = cJSON_GetObjectItem(it, "enabled");
        if (cJSON_IsNumber(pid) && cJSON_IsBool(en)) panels_set_enabled(pid->valueint, cJSON_IsTrue(en));
        else err = ESP_ERR_INVALID_ARG;
    }
    if (err == ESP_OK) {
        it = cJSON_GetObjectItem(j, "m1");
        if (cJSON_IsNumber(it) && it->valuedouble >= 0 && it->valuedouble <= TH_M1_ON) thermostat_set_mode1((th_mode1_t)it->valueint);
        it = cJSON_GetObjectItem(j, "m2");
        if (cJSON_IsNumber(it) && it->valuedouble >= 0 && it->valuedouble <= TH_M2_FIXED) thermostat_set_mode2((th_mode2_t)it->valueint);
        if (tenths(cJSON_GetObjectItem(j, "setpoint"), &v)) thermostat_set_setpoint(v);   /* ultimo: vince sui ricalcoli */
    }
    cJSON_Delete(j);
    if (err != ESP_OK) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "valori non validi");
    return send_json(req, thermo_json());
}

static void profile_to_str(const uint8_t *p, char *s)
{
    for (int i = 0; i < TH_SLOTS; i++) s[i] = (char)('0' + p[i]);
    s[TH_SLOTS] = 0;
}

static esp_err_t thermo_sched_get_h(httpd_req_t *req)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *days = cJSON_AddArrayToObject(o, "days");
    uint8_t p[TH_SLOTS];
    char s[TH_SLOTS + 1];
    for (int d = 0; d < 7; d++) {
        thermostat_get_profile(d, p);
        profile_to_str(p, s);
        cJSON_AddItemToArray(days, cJSON_CreateString(s));
    }
    thermostat_get_profile(TH_PROG_P1, p);
    profile_to_str(p, s);
    cJSON_AddStringToObject(o, "p1", s);
    thermostat_get_profile(TH_PROG_P2, p);
    profile_to_str(p, s);
    cJSON_AddStringToObject(o, "p2", s);
    return send_json(req, o);
}

static bool str_to_profile(const cJSON *v, uint8_t *p)
{
    if (!cJSON_IsString(v) || strlen(v->valuestring) != TH_SLOTS) return false;
    for (int i = 0; i < TH_SLOTS; i++) {
        char ch = v->valuestring[i];
        if (ch < '0' || ch > '2') return false;
        p[i] = (uint8_t)(ch - '0');
    }
    return true;
}

/* body: {"day": 0..8, "slots": "48 cifre 0-2"} oppure {"days":[7 stringhe]}, "p1", "p2" */
static esp_err_t thermo_sched_post_h(httpd_req_t *req)
{
    cJSON *j = read_json_body(req);
    if (!j) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "JSON non valido");
    uint8_t p[TH_SLOTS];
    bool ok = true;
    cJSON *days = cJSON_GetObjectItem(j, "days");
    if (cJSON_IsArray(days) && cJSON_GetArraySize(days) == 7) {
        for (int d = 0; d < 7 && ok; d++) {
            ok = str_to_profile(cJSON_GetArrayItem(days, d), p) && thermostat_set_profile(d, p) == ESP_OK;
        }
    }
    cJSON *it = cJSON_GetObjectItem(j, "p1");
    if (ok && it) ok = str_to_profile(it, p) && thermostat_set_profile(TH_PROG_P1, p) == ESP_OK;
    it = cJSON_GetObjectItem(j, "p2");
    if (ok && it) ok = str_to_profile(it, p) && thermostat_set_profile(TH_PROG_P2, p) == ESP_OK;
    cJSON_Delete(j);
    if (!ok) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "profilo non valido");
    return send_ok(req);
}

/* ---------- info e OTA ---------- */

static esp_err_t info_get_h(httpd_req_t *req)
{
    const esp_app_desc_t *d = esp_app_get_description();
    const esp_partition_t *run = esp_ota_get_running_partition();
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "project", d->project_name);
    cJSON_AddStringToObject(o, "version", d->version);
    cJSON_AddStringToObject(o, "idf", d->idf_ver);
    cJSON_AddStringToObject(o, "date", d->date);
    cJSON_AddStringToObject(o, "time", d->time);
    cJSON_AddStringToObject(o, "partition", run ? run->label : "?");
    /* memoria: utile per controllare dal vivo che la RAM interna regga mentre si usa la radio */
    cJSON_AddNumberToObject(o, "free_internal", (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(o, "min_free_internal", (double)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(o, "largest_internal", (double)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(o, "free_psram", (double)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return send_json(req, o);
}

static esp_err_t sensor_get_h(httpd_req_t *req)
{
    cJSON *o = cJSON_CreateObject();
    float t, h, p;
    bool ok = bme280_get(&t, &h, &p);
    cJSON_AddBoolToObject(o, "valid", ok);
    if (ok) {
        cJSON_AddNumberToObject(o, "temperature", (double)t);
        cJSON_AddNumberToObject(o, "humidity", (double)h);
        cJSON_AddNumberToObject(o, "pressure", (double)p);
    }
    return send_json(req, o);
}

static bool ota_password_ok(httpd_req_t *req)
{
    char v[64];
    size_t n = httpd_req_get_hdr_value_len(req, "X-OTA-Password");
    const char *p = CONFIG_SVEGLIA_OTA_PASSWORD;
    if (n == 0 || n >= sizeof(v) || n != strlen(p)) return false;
    if (httpd_req_get_hdr_value_str(req, "X-OTA-Password", v, sizeof(v)) != ESP_OK) return false;
    unsigned diff = 0;
    for (size_t i = 0; i < n; i++) diff |= (unsigned char)(v[i] ^ p[i]);   /* confronto a tempo costante */
    return diff == 0;
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500));   /* lascia il tempo di inviare la risposta */
    esp_restart();
}

static esp_err_t ota_post(httpd_req_t *req)
{
    if (!ota_password_ok(req)) return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "password errata");

    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    size_t total = req->content_len;
    if (!part) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "nessuna partizione OTA");
    if (total < 1024 || total > part->size) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "dimensione del firmware non valida");
    }

    audio_stop();   /* meno carico su rete, CPU e SD durante l'aggiornamento */

    uint8_t *buf = malloc(UPLOAD_CHUNK);
    if (!buf) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "memoria");

    /* primo blocco: servono almeno gli header per riconoscere il firmware */
    size_t need = total < 512 ? total : 512, have = 0;
    int timeouts = 0;
    while (have < need) {
        int n = httpd_req_recv(req, (char *)buf + have, UPLOAD_CHUNK - have);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
        if (n <= 0) { free(buf); return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ricezione interrotta"); }
        have += n;
    }

    const size_t desc_off = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
    const esp_app_desc_t *nd = (const esp_app_desc_t *)(buf + desc_off);
    const esp_app_desc_t *cur = esp_app_get_description();
    if (have < desc_off + sizeof(esp_app_desc_t) || buf[0] != ESP_IMAGE_HEADER_MAGIC ||
        nd->magic_word != ESP_APP_DESC_MAGIC_WORD || strncmp(nd->project_name, cur->project_name, sizeof(nd->project_name)) != 0) {
        free(buf);
        ESP_LOGW(TAG, "OTA rifiutato: il file non e' un firmware di questo progetto");
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "il file non e' un firmware valido per questa scheda");
    }
    ESP_LOGI(TAG, "OTA: %s -> %s, versione %s (%u byte)", cur->version, part->label, nd->version, (unsigned)total);

    esp_ota_handle_t h = 0;
    esp_err_t err = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &h);
    size_t remaining = total;
    if (err == ESP_OK) {
        err = esp_ota_write(h, buf, have);
        remaining -= have;
    }
    timeouts = 0;
    while (err == ESP_OK && remaining > 0) {
        int n = httpd_req_recv(req, (char *)buf, remaining < UPLOAD_CHUNK ? remaining : UPLOAD_CHUNK);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > 5) err = ESP_ERR_TIMEOUT;
            continue;
        }
        if (n <= 0) { err = ESP_FAIL; break; }
        timeouts = 0;
        err = esp_ota_write(h, buf, n);
        remaining -= n;
    }
    free(buf);

    if (err == ESP_OK) err = esp_ota_end(h);          /* controlla integrita' e checksum dell'immagine */
    else if (h) esp_ota_abort(h);
    if (err == ESP_OK) err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA fallito: %s", esp_err_to_name(err));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "aggiornamento fallito, il firmware attuale e' intatto");
    }

    ESP_LOGI(TAG, "OTA completato: riavvio");
    send_ok(req);
    xTaskCreate(restart_task, "ota_restart", 2048, NULL, 5, NULL);
    return ESP_OK;
}

/* ---------- impostazioni schermo ---------- */

static esp_err_t settings_get_h(httpd_req_t *req)
{
    settings_t s;
    settings_get(&s);
    char ds[8], de[8];
    snprintf(ds, sizeof(ds), "%02d:%02d", s.dim_start_h, s.dim_start_m);
    snprintf(de, sizeof(de), "%02d:%02d", s.dim_end_h, s.dim_end_m);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "idle", s.idle_minutes);
    cJSON_AddBoolToObject(o, "dim", s.dim_enabled);
    cJSON_AddStringToObject(o, "ds", ds);
    cJSON_AddStringToObject(o, "de", de);
    cJSON_AddNumberToObject(o, "level", s.dim_level);
    return send_json(req, o);
}

static bool parse_hhmm(const cJSON *v, uint8_t *h, uint8_t *m)
{
    int hh, mm;
    if (!cJSON_IsString(v) || sscanf(v->valuestring, "%d:%d", &hh, &mm) != 2 || hh < 0 || hh > 23 || mm < 0 || mm > 59) return false;
    *h = hh;
    *m = mm;
    return true;
}

static esp_err_t settings_post_h(httpd_req_t *req)
{
    cJSON *j = read_json_body(req);
    if (!j) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "JSON non valido");
    settings_t s;
    settings_get(&s);

    int idle = json_int(j, "idle", s.idle_minutes), level = json_int(j, "level", s.dim_level);
    bool ok = idle >= 0 && idle <= 240 && level >= 1 && level <= 100;
    if (ok) {
        s.idle_minutes = idle;
        s.dim_level = level;
        cJSON *dim = cJSON_GetObjectItem(j, "dim");
        if (cJSON_IsBool(dim)) s.dim_enabled = cJSON_IsTrue(dim);
        cJSON *ds = cJSON_GetObjectItem(j, "ds"), *de = cJSON_GetObjectItem(j, "de");
        if (ds && !parse_hhmm(ds, &s.dim_start_h, &s.dim_start_m)) ok = false;
        if (de && !parse_hhmm(de, &s.dim_end_h, &s.dim_end_m)) ok = false;
    }
    cJSON_Delete(j);
    if (!ok || settings_set(&s) != ESP_OK) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "valori non validi");
    return send_ok(req);
}

/* ---------- data e ora ---------- */

static esp_err_t time_get_h(httpd_req_t *req)
{
    cJSON *o = cJSON_CreateObject();
    bool valid = net_time_valid();
    char date[16] = "", clock[8] = "";
    if (valid) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(date, sizeof(date), "%Y-%m-%d", &tm);
        strftime(clock, sizeof(clock), "%H:%M", &tm);
    }
    cJSON_AddBoolToObject(o, "valid", valid);
    cJSON_AddBoolToObject(o, "synced", net_time_synced());
    cJSON_AddStringToObject(o, "date", date);
    cJSON_AddStringToObject(o, "time", clock);
    return send_json(req, o);
}

/* body: {"date":"AAAA-MM-GG","time":"HH:MM"} (ora locale) */
static esp_err_t time_post_h(httpd_req_t *req)
{
    cJSON *j = read_json_body(req);
    if (!j) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "JSON non valido");
    const cJSON *d = cJSON_GetObjectItem(j, "date"), *t = cJSON_GetObjectItem(j, "time");
    int y, mo, day, h, mi;
    bool ok = cJSON_IsString(d) && cJSON_IsString(t) && sscanf(d->valuestring, "%d-%d-%d", &y, &mo, &day) == 3 &&
              sscanf(t->valuestring, "%d:%d", &h, &mi) == 2 && net_set_time(y, mo, day, h, mi);
    cJSON_Delete(j);
    if (!ok) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "data o ora non valida");
    return send_ok(req);
}

/* ---------- dispositivo e MQTT ---------- */

static void apply_name(void)
{
    char name[REMOTE_NAME_MAX];
    remote_get_name(name, sizeof(name));
    mdns_hostname_set(name);          /* http://<nome>.local/ */
    mdns_instance_name_set(name);
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (sta) esp_netif_set_hostname(sta, name);   /* il router lo vede al prossimo collegamento */
}

static esp_err_t device_get_h(httpd_req_t *req)
{
    char name[REMOTE_NAME_MAX];
    remote_mqtt_t m;
    remote_get_name(name, sizeof(name));
    remote_get_mqtt(&m);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", name);
    cJSON_AddStringToObject(o, "mqtt_host", m.host);
    char prefix[REMOTE_PREFIX_MAX];
    remote_get_prefix(prefix, sizeof(prefix));
    cJSON_AddStringToObject(o, "mqtt_prefix", prefix);
    cJSON_AddNumberToObject(o, "mqtt_port", m.port);
    cJSON_AddStringToObject(o, "mqtt_user", m.user);
    cJSON_AddBoolToObject(o, "mqtt_pass_set", m.pass[0] != 0);   /* la password non si rilegge */
    cJSON_AddBoolToObject(o, "mqtt_connected", remote_mqtt_connected());
    return send_json(req, o);
}

static bool copy_field(const cJSON *j, const char *key, char *out, size_t len)
{
    const cJSON *v = cJSON_GetObjectItem(j, key);
    if (!v) return true;
    if (!cJSON_IsString(v) || strlen(v->valuestring) >= len) return false;
    strcpy(out, v->valuestring);
    return true;
}

/* body (tutti facoltativi): name, mqtt_host, mqtt_port, mqtt_user, mqtt_pass */
static esp_err_t device_post_h(httpd_req_t *req)
{
    cJSON *j = read_json_body(req);
    if (!j) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "JSON non valido");
    remote_mqtt_t m;
    remote_get_mqtt(&m);
    bool mqtt = cJSON_GetObjectItem(j, "mqtt_host") != NULL;
    bool ok = copy_field(j, "mqtt_host", m.host, sizeof(m.host)) && copy_field(j, "mqtt_user", m.user, sizeof(m.user)) &&
              copy_field(j, "mqtt_pass", m.pass, sizeof(m.pass));
    const cJSON *port = cJSON_GetObjectItem(j, "mqtt_port");
    if (cJSON_IsNumber(port)) {
        if (port->valueint < 1 || port->valueint > 65535) ok = false;
        else m.port = (uint16_t)port->valueint;
    }
    if (!m.user[0]) m.pass[0] = 0;
    const cJSON *name = cJSON_GetObjectItem(j, "name");
    if (ok && name) {
        ok = cJSON_IsString(name) && remote_set_name(name->valuestring);
        if (ok) apply_name();
    }
    const cJSON *prefix = cJSON_GetObjectItem(j, "mqtt_prefix");
    if (ok && prefix) ok = cJSON_IsString(prefix) && remote_set_prefix(prefix->valuestring);
    if (ok && mqtt) ok = remote_set_mqtt(&m);
    cJSON_Delete(j);
    if (!ok) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "nome (lettere, numeri, -) o valori non validi");
    return send_ok(req);
}

/* ---------- avvio ---------- */

esp_err_t web_start(void)
{
    if (mdns_init() == ESP_OK) {
        apply_name();   /* nome impostabile da web; predefinito sveglia / sveglia-N */
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    } else {
        ESP_LOGW(TAG, "mDNS non avviato");
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 28;
    cfg.recv_wait_timeout = 20;
    cfg.send_wait_timeout = 20;
    cfg.lru_purge_enable = true;

    httpd_handle_t srv = NULL;
    esp_err_t err = httpd_start(&srv, &cfg);
    if (err != ESP_OK) return err;

    const httpd_uri_t uris[] = {
        {.uri = "/",           .method = HTTP_GET,    .handler = index_get},
        {.uri = "/api/files",  .method = HTTP_GET,    .handler = files_get},
        {.uri = "/api/files",  .method = HTTP_POST,   .handler = files_post},
        {.uri = "/api/files",  .method = HTTP_DELETE, .handler = files_delete},
        {.uri = "/api/radios", .method = HTTP_GET,    .handler = radios_get_h},
        {.uri = "/api/radios", .method = HTTP_POST,   .handler = radios_post_h},
        {.uri = "/api/radios", .method = HTTP_DELETE, .handler = radios_delete_h},
        {.uri = "/api/alarms", .method = HTTP_GET,    .handler = alarms_get_h},
        {.uri = "/api/alarms", .method = HTTP_POST,   .handler = alarms_post_h},
        {.uri = "/api/settings", .method = HTTP_GET,  .handler = settings_get_h},
        {.uri = "/api/settings", .method = HTTP_POST, .handler = settings_post_h},
        {.uri = "/api/info",   .method = HTTP_GET,    .handler = info_get_h},
        {.uri = "/api/device", .method = HTTP_GET,    .handler = device_get_h},
        {.uri = "/api/device", .method = HTTP_POST,   .handler = device_post_h},
        {.uri = "/api/time",   .method = HTTP_GET,    .handler = time_get_h},
        {.uri = "/api/time",   .method = HTTP_POST,   .handler = time_post_h},
        {.uri = "/api/sensor", .method = HTTP_GET,    .handler = sensor_get_h},
        {.uri = "/api/thermo", .method = HTTP_GET,    .handler = thermo_get_h},
        {.uri = "/api/thermo", .method = HTTP_POST,   .handler = thermo_post_h},
        {.uri = "/api/thermo/schedule", .method = HTTP_GET,  .handler = thermo_sched_get_h},
        {.uri = "/api/thermo/schedule", .method = HTTP_POST, .handler = thermo_sched_post_h},
        {.uri = "/api/ota",    .method = HTTP_POST,   .handler = ota_post},
        {.uri = "/api/led",    .method = HTTP_GET,    .handler = led_get_h},
        {.uri = "/api/led",    .method = HTTP_POST,   .handler = led_post_h},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) httpd_register_uri_handler(srv, &uris[i]);
    ESP_LOGI(TAG, "server web attivo: http://sveglia.local/");
    return ESP_OK;
}
