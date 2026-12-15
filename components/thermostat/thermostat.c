#include "thermostat.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "bme280.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "net.h"
#include "nvs.h"
#include "panels.h"

static const char *TAG = "thermo";

#define FIXED_INFINITE 0xFFFFFFFFu
#define CFG_V1_SIZE    14              /* dimensione del blob salvato prima di min_cycle */
#define TEMP_MAX_AGE_MS 300000         /* senza misure valide da 5 minuti la sonda e' considerata assente */

/* stato che sopravvive al riavvio */
typedef struct {
    uint8_t m1, m2;
    int32_t prog_day;                  /* giorno in cui e' stato attivato P1/P2, -1 se non noto */
    uint32_t fixed_left_s;
} persist_t;

static SemaphoreHandle_t s_lock;
static th_config_t s_cfg;
static uint8_t s_sch[TH_PROGS][TH_SLOTS];
static persist_t s_p;
static int16_t s_sp = 200;
static int16_t s_temp;
static bool s_temp_ok, s_heating;    /* s_heating = richiesta di questo pannello */
static bool s_out;                   /* uscita: OR delle richieste di tutti i pannelli attivi */
static int64_t s_temp_ms, s_on_ms = -3600000, s_off_ms = -3600000;
static int s_slot = -1, s_wd, s_last_key = -1;
static int s_gpio = -1;                /* uscita attualmente configurata */
static bool s_dirty_cfg, s_dirty_sch, s_dirty_st;
static int64_t s_dirty_ms;

static const char *LEVEL_NAME[] = {"Antigelo", "Bassa", "Alta"};

/* ---------- valori predefiniti e NVS ---------- */

static void fill(uint8_t *p, int from, int to, uint8_t v)
{
    for (int i = from; i < to && i < TH_SLOTS; i++) p[i] = v;
}

static void set_defaults(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.t_high = 210;
    s_cfg.t_low = 170;
    s_cfg.t_frost = 60;
    s_cfg.fixed_sp = 200;
    s_cfg.fixed_minutes = 120;
    s_cfg.hyst = 3;
    s_cfg.min_cycle = 2;
    s_cfg.heat_gpio = 14;
    s_cfg.heat_active_high = true;
    for (int d = 0; d < TH_PROGS; d++) fill(s_sch[d], 0, TH_SLOTS, TH_LOW);
    for (int d = 0; d < 5; d++) {            /* lun-ven: mattina 06:30-08:30, sera 17:00-22:30 */
        fill(s_sch[d], 13, 17, TH_HIGH);
        fill(s_sch[d], 34, 45, TH_HIGH);
    }
    for (int d = 5; d < 7; d++) fill(s_sch[d], 15, 46, TH_HIGH);   /* weekend 07:30-23:00 */
    fill(s_sch[TH_PROG_P1], 15, 46, TH_HIGH);                       /* P1: giornata festiva */
    fill(s_sch[TH_PROG_P2], 0, TH_SLOTS, TH_FROST);                 /* P2: assenza */
    memset(&s_p, 0, sizeof(s_p));
    s_p.prog_day = -1;
}

static void nvs_load(void)
{
    nvs_handle_t h;
    if (nvs_open("thermo", NVS_READONLY, &h) != ESP_OK) return;
    th_config_t c = s_cfg;   /* i campi non presenti nel blob salvato restano ai valori predefiniti */
    size_t sz = sizeof(c);
    if (nvs_get_blob(h, "cfg", &c, &sz) == ESP_OK && (sz == sizeof(c) || sz == CFG_V1_SIZE)) s_cfg = c;
    uint8_t sch[TH_PROGS][TH_SLOTS];
    sz = sizeof(sch);
    if (nvs_get_blob(h, "sch", sch, &sz) == ESP_OK && sz == sizeof(sch)) memcpy(s_sch, sch, sizeof(sch));
    persist_t p;
    sz = sizeof(p);
    if (nvs_get_blob(h, "st", &p, &sz) == ESP_OK && sz == sizeof(p) && p.m1 <= TH_M1_ON && p.m2 <= TH_M2_FIXED) s_p = p;
    nvs_close(h);
}

static void nvs_save(void)
{
    th_config_t c = s_cfg;
    uint8_t sch[TH_PROGS][TH_SLOTS];
    memcpy(sch, s_sch, sizeof(sch));
    persist_t p = s_p;
    bool dc = s_dirty_cfg, ds = s_dirty_sch, dt = s_dirty_st;
    s_dirty_cfg = s_dirty_sch = s_dirty_st = false;
    xSemaphoreGive(s_lock);   /* la scrittura in flash puo' richiedere tempo: fuori dal lock */
    nvs_handle_t h;
    if (nvs_open("thermo", NVS_READWRITE, &h) == ESP_OK) {
        if (dc) nvs_set_blob(h, "cfg", &c, sizeof(c));
        if (ds) nvs_set_blob(h, "sch", sch, sizeof(sch));
        if (dt) nvs_set_blob(h, "st", &p, sizeof(p));
        nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void mark_dirty(bool cfg, bool sch, bool st)
{
    s_dirty_cfg |= cfg;
    s_dirty_sch |= sch;
    s_dirty_st |= st;
    s_dirty_ms = esp_timer_get_time() / 1000;
}

/* ---------- uscita ---------- */

/* pin liberi da altre funzioni; di quelli sui connettori solo 13 e 14 (J5, lasciati liberi dall'encoder) */
static bool gpio_allowed(int g)
{
    static const int ok[] = {1, 2, 7, 13, 14, 33, 34, 42, 43, 44, 48};
    for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++) {
        if (ok[i] == g) return true;
    }
    return false;
}

static void output_apply_pin(void)
{
    if (s_gpio >= 0 && s_gpio != s_cfg.heat_gpio) {
        gpio_set_level(s_gpio, !s_cfg.heat_active_high);
        gpio_reset_pin(s_gpio);
        s_gpio = -1;
    }
    if (s_cfg.heat_gpio >= 0 && s_gpio != s_cfg.heat_gpio) {
        gpio_reset_pin(s_cfg.heat_gpio);
        gpio_set_level(s_cfg.heat_gpio, !s_cfg.heat_active_high);   /* a riposo prima di abilitare l'uscita */
        gpio_set_direction(s_cfg.heat_gpio, GPIO_MODE_OUTPUT);
        s_gpio = s_cfg.heat_gpio;
    }
}

static void output_set(bool on)
{
    if (s_gpio >= 0) gpio_set_level(s_gpio, on == s_cfg.heat_active_high);
}

/* ---------- sorgente attiva e setpoint ---------- */

static int16_t level_temp(int level)
{
    return level == TH_HIGH ? s_cfg.t_high : level == TH_LOW ? s_cfg.t_low : s_cfg.t_frost;
}

/* livello della sorgente attiva (0..2) o -1 se non c'e' un profilo; *src identifica la sorgente */
static int source_level(int *src)
{
    if (s_p.m2 == TH_M2_P1 || s_p.m2 == TH_M2_P2) {
        int prog = s_p.m2 == TH_M2_P1 ? TH_PROG_P1 : TH_PROG_P2;
        *src = 3 + (s_p.m2 - TH_M2_P1);
        return s_slot < 0 ? TH_LOW : s_sch[prog][s_slot];
    }
    if (s_p.m2 == TH_M2_FIXED) {
        *src = 5;
        return -1;
    }
    switch (s_p.m1) {
    case TH_M1_WEEKLY:
        *src = 1;
        return s_slot < 0 ? TH_LOW : s_sch[s_wd][s_slot];
    case TH_M1_ON:
        *src = 2;
        return TH_HIGH;
    default:
        *src = 0;
        return -1;
    }
}

/* ricalcola il setpoint dalla sorgente attiva (a lock preso) */
static void recompute(void)
{
    int src;
    int level = source_level(&src);
    if (s_p.m2 == TH_M2_FIXED) s_sp = s_cfg.fixed_sp;
    else if (level >= 0) s_sp = level_temp(level);
    s_last_key = (src << 4) | (level + 1);
}

static bool is_enabled(void) { return !(s_p.m1 == TH_M1_OFF && s_p.m2 == TH_M2_OFF); }

static int32_t today_key(void)
{
    if (!net_time_valid()) return -1;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    return tm.tm_year * 400 + tm.tm_yday;
}

static void describe(char *buf, size_t len)
{
    int src;
    int level = source_level(&src);
    switch (src) {
    case 0: snprintf(buf, len, "Spento"); break;
    case 1: snprintf(buf, len, "Settimanale: %s", LEVEL_NAME[level]); break;
    case 2: snprintf(buf, len, "Sempre acceso"); break;
    case 3:
    case 4: snprintf(buf, len, "P%d: %s", src - 2, LEVEL_NAME[level]); break;
    default:
        if (s_p.fixed_left_s == FIXED_INFINITE) snprintf(buf, len, "Manuale");
        else snprintf(buf, len, "Manuale %u min", (unsigned)((s_p.fixed_left_s + 59) / 60));
        break;
    }
}

/* ---------- ciclo di controllo (1 Hz) ---------- */

static void thermo_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        int64_t now_ms = esp_timer_get_time() / 1000;

        float t, h, p;
        bool got = bme280_get(&t, &h, &p);

        xSemaphoreTake(s_lock, portMAX_DELAY);

        /* ora corrente: mezzora e giorno della settimana (lunedi' = 0) */
        if (net_time_valid()) {
            time_t now = time(NULL);
            struct tm tm;
            localtime_r(&now, &tm);
            s_slot = (tm.tm_hour * 60 + tm.tm_min) / 30;
            s_wd = (tm.tm_wday + 6) % 7;
        } else {
            s_slot = -1;
        }

        /* scadenze: P1/P2 a fine giornata, T.fissa dopo il tempo impostato */
        bool changed = false;
        if (s_p.m2 == TH_M2_P1 || s_p.m2 == TH_M2_P2) {
            int32_t today = today_key();
            if (s_p.prog_day < 0 && today >= 0) {
                s_p.prog_day = today;
                mark_dirty(false, false, true);
            } else if (today >= 0 && today != s_p.prog_day) {
                s_p.m2 = TH_M2_OFF;
                changed = true;
            }
        } else if (s_p.m2 == TH_M2_FIXED && s_p.fixed_left_s != FIXED_INFINITE) {
            if (s_p.fixed_left_s > 0) s_p.fixed_left_s--;
            if (s_p.fixed_left_s == 0) {
                s_p.m2 = TH_M2_OFF;
                changed = true;
            } else if (s_p.fixed_left_s % 60 == 0) {
                mark_dirty(false, false, true);
            }
        }
        if (changed) {
            ESP_LOGI(TAG, "selettore 2 disattivato");
            mark_dirty(false, false, true);
            recompute();
        }

        /* cambio di stato (nuova mezzora con livello diverso, ecc.): il setpoint si riallinea */
        int src;
        int level = source_level(&src);
        int key = (src << 4) | (level + 1);
        if (key != s_last_key) {
            recompute();
            ESP_LOGI(TAG, "nuovo stato: setpoint %d.%d", s_sp / 10, s_sp % 10);
        }

        /* temperatura */
        if (got) {
            s_temp = (int16_t)(t * 10 + (t < 0 ? -0.5f : 0.5f));
            s_temp_ms = now_ms;
        }
        s_temp_ok = s_temp_ms > 0 && now_ms - s_temp_ms < TEMP_MAX_AGE_MS;

        /* regolazione con isteresi e tempi minimi */
        bool enabled = is_enabled();
        bool want = s_heating;
        bool forced = !enabled || !s_temp_ok;
        if (forced) {
            /* senza sonda: solo Sempre acceso e Manuale (scelti dall'utente) accendono lo stesso */
            want = !s_temp_ok && (s_p.m2 == TH_M2_FIXED || (s_p.m2 == TH_M2_OFF && s_p.m1 == TH_M1_ON));
        } else if (!s_heating && s_temp <= s_sp - (int)s_cfg.hyst) {
            want = true;
        } else if (s_heating && s_temp >= s_sp) {
            want = false;
        }
        if (want != s_heating && !forced) {
            int64_t min_ms = (int64_t)s_cfg.min_cycle * 60000;
            if (want && now_ms - s_off_ms < min_ms) want = false;
            if (!want && now_ms - s_on_ms < min_ms) want = true;
        }
        if (want != s_heating) {
            s_heating = want;
            if (want) s_on_ms = now_ms;
            else s_off_ms = now_ms;
            ESP_LOGI(TAG, "richiesta calore %s (temp %d, setpoint %d)", want ? "ON" : "OFF", s_temp, s_sp);
        }
        panels_set_demand(s_heating);
        bool out = panels_any_demand();
        if (out != s_out) ESP_LOGI(TAG, "rele' %s", out ? "ON" : "OFF");
        s_out = out;
        output_set(s_out);

        /* salvataggio ritardato (2 s dall'ultima modifica) */
        if ((s_dirty_cfg || s_dirty_sch || s_dirty_st) && now_ms - s_dirty_ms >= 2000) nvs_save();

        xSemaphoreGive(s_lock);
    }
}

/* ---------- API ---------- */

esp_err_t thermostat_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    set_defaults();
    nvs_load();
    if (s_cfg.heat_gpio >= 0 && !gpio_allowed(s_cfg.heat_gpio)) s_cfg.heat_gpio = -1;
    bme280_set_offset(s_cfg.offset / 10.0f);
    output_apply_pin();
    output_set(false);
    recompute();
    ESP_ERROR_CHECK(panels_init());
    s_last_key = -1;   /* il primo ciclo riallinea il setpoint quando l'ora e' nota */
    if (xTaskCreate(thermo_task, "thermo", 4096, NULL, 2, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

void thermostat_get_status(th_status_t *o)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(o, 0, sizeof(*o));
    o->m1 = s_p.m1;
    o->m2 = s_p.m2;
    o->setpoint = s_sp;
    o->temp = s_temp;
    o->temp_ok = s_temp_ok;
    o->heating = s_out;
    o->demand = s_heating;
    o->enabled = is_enabled();
    o->slot = s_slot;
    int src;
    o->level = source_level(&src);
    o->fixed_left_s = s_p.m2 == TH_M2_FIXED ? s_p.fixed_left_s : 0;
    describe(o->desc, sizeof(o->desc));
    xSemaphoreGive(s_lock);
}

void thermostat_get_config(th_config_t *o)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *o = s_cfg;
    xSemaphoreGive(s_lock);
}

esp_err_t thermostat_set_config(const th_config_t *c)
{
    if (c->t_high < 50 || c->t_high > 300 || c->t_low < 50 || c->t_low > 300 || c->t_frost < 20 || c->t_frost > 150 ||
        c->fixed_sp < 50 || c->fixed_sp > 300 || c->fixed_minutes > 4320 || c->offset < -50 || c->offset > 50 ||
        c->hyst < 1 || c->hyst > 20 || c->min_cycle > 30 || (c->heat_gpio >= 0 && !gpio_allowed(c->heat_gpio))) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = *c;
    bme280_set_offset(s_cfg.offset / 10.0f);
    output_apply_pin();
    output_set(s_out);
    recompute();   /* le temperature dei livelli sono cambiate */
    mark_dirty(true, false, false);
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

void thermostat_set_mode1(th_mode1_t m)
{
    if (m > TH_M1_ON) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_p.m1 = m;
    recompute();
    mark_dirty(false, false, true);
    xSemaphoreGive(s_lock);
}

void thermostat_set_mode2(th_mode2_t m)
{
    if (m > TH_M2_FIXED) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_p.m2 = m;
    s_p.prog_day = (m == TH_M2_P1 || m == TH_M2_P2) ? today_key() : -1;
    if (m == TH_M2_FIXED) s_p.fixed_left_s = s_cfg.fixed_minutes ? (uint32_t)s_cfg.fixed_minutes * 60 : FIXED_INFINITE;
    recompute();
    mark_dirty(false, false, true);
    xSemaphoreGive(s_lock);
}

void thermostat_set_setpoint(int16_t tenths)
{
    if (tenths < 50) tenths = 50;
    if (tenths > 300) tenths = 300;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_sp = tenths;
    if (s_p.m2 == TH_M2_FIXED) {   /* con T.fissa il valore corretto a mano diventa il suo setpoint */
        s_cfg.fixed_sp = tenths;
        mark_dirty(true, false, false);
    }
    xSemaphoreGive(s_lock);
}

bool thermostat_get_profile(int prog, uint8_t out[TH_SLOTS])
{
    if (prog < 0 || prog >= TH_PROGS) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(out, s_sch[prog], TH_SLOTS);
    xSemaphoreGive(s_lock);
    return true;
}

esp_err_t thermostat_set_profile(int prog, const uint8_t in[TH_SLOTS])
{
    if (prog < 0 || prog >= TH_PROGS) return ESP_ERR_INVALID_ARG;
    for (int i = 0; i < TH_SLOTS; i++) {
        if (in[i] > TH_HIGH) return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_sch[prog], in, TH_SLOTS);
    mark_dirty(false, true, false);   /* se cambia il livello della mezzora corrente, il ciclo riallinea il setpoint */
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

void thermostat_active_profile(uint8_t out[TH_SLOTS])
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_p.m2 == TH_M2_P1) memcpy(out, s_sch[TH_PROG_P1], TH_SLOTS);
    else if (s_p.m2 == TH_M2_P2) memcpy(out, s_sch[TH_PROG_P2], TH_SLOTS);
    else if (s_p.m2 == TH_M2_FIXED) memset(out, 255, TH_SLOTS);
    else if (s_p.m1 == TH_M1_WEEKLY) memcpy(out, s_sch[s_wd], TH_SLOTS);
    else if (s_p.m1 == TH_M1_ON) memset(out, TH_HIGH, TH_SLOTS);
    else memset(out, 255, TH_SLOTS);
    xSemaphoreGive(s_lock);
}
