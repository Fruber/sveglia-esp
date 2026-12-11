#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "alarms.h"
#include "bme280.h"
#include "esp_log.h"
#include "board.h"
#include "net.h"
#include "settings.h"
#include "ui_internal.h"

/* Pagina di inattivita': ora grande, data e prossima sveglia in piccolo.
 * Qualsiasi attivita' (tocco, encoder, sveglia) riporta alla pagina principale.
 * La luminosita' ridotta vale solo qui e solo nella finestra oraria impostata, altrimenti 100%. */

static const char *TAG = "idle";
static lv_obj_t *s_timer_lbl, *s_idle_page, *s_env, *s_time, *s_date, *s_next;
static uint32_t s_enter_tick;
static int s_last_bl = -1;     /* luminosita' obiettivo */
static int s_cur_bl = 100;     /* luminosita' effettiva in questo momento */
static float s_fade_from, s_fade_to;

#define DIM_FADE_MS 2000       /* durata della discesa di luminosita' */
static int s_div;

static const char *DAYS[] = {"Domenica", "Lunedi'", "Martedi'", "Mercoledi'", "Giovedi'", "Venerdi'", "Sabato"};
static const char *DAYS_SHORT[] = {"Dom", "Lun", "Mar", "Mer", "Gio", "Ven", "Sab"};
static const char *MONTHS[] = {"gen", "feb", "mar", "apr", "mag", "giu", "lug", "ago", "set", "ott", "nov", "dic"};

static bool in_dim_window(const settings_t *s)
{
    if (!s->dim_enabled || !net_time_valid()) return false;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    int m = tm.tm_hour * 60 + tm.tm_min;
    int start = s->dim_start_h * 60 + s->dim_start_m;
    int end = s->dim_end_h * 60 + s->dim_end_m;
    if (start == end) return false;
    return start < end ? (m >= start && m < end) : (m >= start || m < end);   /* anche a cavallo della mezzanotte */
}

static lv_obj_t *s_flame;

static void refresh_labels(void)
{
    ui_thermo_flame_update(s_flame);
    {
        char tb[48];
        if (ui_timer_summary(tb, sizeof(tb))) {
            lv_label_set_text(s_timer_lbl, tb);
            lv_obj_remove_flag(s_timer_lbl, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_timer_lbl, LV_OBJ_FLAG_HIDDEN);
        }
    }
    float te, hu, pr;
    if (bme280_get(&te, &hu, &pr)) {
        int t10 = (int)(te * 10 + (te < 0 ? -0.5f : 0.5f));   /* il printf di LVGL non supporta %f */
        lv_label_set_text_fmt(s_env, "%s%d.%d C   %d %%   %d hPa", t10 < 0 ? "-" : "", abs(t10) / 10, abs(t10) % 10,
                              (int)(hu + 0.5f), (int)(pr + 0.5f));
    } else {
        lv_label_set_text(s_env, "");
    }
    if (!net_time_valid()) {
        lv_label_set_text(s_time, "--:--");
        lv_label_set_text(s_date, "");
        lv_label_set_text(s_next, "");
        return;
    }
    time_t now = time(NULL);
    struct tm tn;
    localtime_r(&now, &tn);
    lv_label_set_text_fmt(s_time, "%02d:%02d", tn.tm_hour, tn.tm_min);
    lv_label_set_text_fmt(s_date, "%s %d %s %d", DAYS[tn.tm_wday], tn.tm_mday, MONTHS[tn.tm_mon], tn.tm_year + 1900);

    time_t when;
    int idx;
    alarm_t a;
    if (alarms_next(&when, &idx) && alarms_get(idx, &a)) {
        struct tm tw;
        localtime_r(&when, &tw);
        /* distanza in giorni di calendario tra oggi e il giorno della sveglia */
        struct tm d0 = tn, d1 = tw;
        d0.tm_hour = d0.tm_min = d0.tm_sec = 0; d0.tm_isdst = -1;
        d1.tm_hour = d1.tm_min = d1.tm_sec = 0; d1.tm_isdst = -1;
        int days = (int)((mktime(&d1) - mktime(&d0) + 43200) / 86400);
        char day[16];
        if (days == 0) snprintf(day, sizeof(day), "Oggi");
        else if (days == 1) snprintf(day, sizeof(day), "Domani");
        else snprintf(day, sizeof(day), "%s", DAYS_SHORT[tw.tm_wday]);
        lv_label_set_text_fmt(s_next, LV_SYMBOL_BELL " %s %02d:%02d", day, tw.tm_hour, tw.tm_min);
    } else {
        lv_label_set_text(s_next, "Nessuna sveglia attiva");
    }
}

static void set_bl(int pct)
{
    s_cur_bl = pct;
    board_set_backlight((uint8_t)pct);
}

/* l'occhio percepisce la luminosita' in modo logaritmico: si interpola in modo esponenziale, cosi' la discesa appare uniforme */
static void fade_anim_cb(void *var, int32_t v)
{
    float t = v / 1000.0f;
    int p = (int)(s_fade_from * powf(s_fade_to / s_fade_from, t) + 0.5f);
    if (p != s_cur_bl) set_bl(p);
}

/* verso il basso: dissolvenza di DIM_FADE_MS; verso l'alto (risveglio) e' immediato */
static void backlight_to(int target)
{
    lv_anim_delete(&s_fade_from, fade_anim_cb);   /* ferma una dissolvenza in corso */
    if (target >= 1 && target < s_cur_bl) {
        s_fade_from = (float)s_cur_bl;
        s_fade_to = (float)target;
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, &s_fade_from);
        lv_anim_set_exec_cb(&a, fade_anim_cb);
        lv_anim_set_values(&a, 0, 1000);
        lv_anim_set_duration(&a, DIM_FADE_MS);
        lv_anim_set_path_cb(&a, lv_anim_path_linear);
        lv_anim_start(&a);
    } else {
        set_bl(target);
    }
}

static void idle_pressed_cb(lv_event_t *e)
{
    ESP_LOGI(TAG, "tocco sulla pagina di inattivita': torno alla principale");
    lv_screen_load(ui_main_page());
}

static void idle_timer_cb(lv_timer_t *t)
{
    /* l'encoder non passa da un indev LVGL: la sua attivita' la segnaliamo noi */
    int delta;
    bool pressed;
    board_encoder_read(&delta, &pressed);
    if (delta != 0 || pressed) {
        static uint32_t last_log;
        if (lv_tick_elaps(last_log) > 1000) {
            ESP_LOGI(TAG, "encoder: delta=%d premuto=%d", delta, pressed);
            last_log = lv_tick_get();
        }
        lv_display_trigger_activity(board_display());
    }

    settings_t s;
    settings_get(&s);
    uint32_t inactive = lv_display_get_inactive_time(board_display());
    bool busy = alarms_state() != ALARM_IDLE;
    bool on_idle = lv_screen_active() == s_idle_page;

    if (!on_idle) {
        if (s.idle_minutes > 0 && !busy && inactive >= (uint32_t)s.idle_minutes * 60000u) {
            s_enter_tick = lv_tick_get();
            s_div = 0;
            ESP_LOGI(TAG, "entro in inattivita': inattivo da %u ms (soglia %u min)", (unsigned)inactive, s.idle_minutes);
            refresh_labels();
            lv_screen_load(s_idle_page);
            on_idle = true;
        }
    } else if (busy) {
        ESP_LOGI(TAG, "sveglia in corso: esco dall'inattivita'");
        ui_alarm_tick();   /* una sveglia e' partita: mostra la sua pagina */
        on_idle = false;
    } else if (inactive + 200 < lv_tick_elaps(s_enter_tick)) {
        ESP_LOGI(TAG, "risveglio: inattivo %u ms, dall'ingresso %u ms", (unsigned)inactive, (unsigned)lv_tick_elaps(s_enter_tick));
        lv_screen_load(ui_main_page());   /* attivita' dopo l'ingresso in inattivita' */
        on_idle = false;
    } else if (++s_div >= 5) {
        s_div = 0;
        refresh_labels();
    }

    int want = (on_idle && in_dim_window(&s)) ? s.dim_level : 100;
    if (want != s_last_bl) {
        ESP_LOGI(TAG, "luminosita' %d%% -> %d%%", s_last_bl, want);
        backlight_to(want);
        s_last_bl = want;
    }
}

void ui_idle_build(void)
{
    s_idle_page = ui_new_page();
    lv_obj_add_event_cb(s_idle_page, idle_pressed_cb, LV_EVENT_PRESSED, NULL);

    /* ora in grande: font 48 ingrandito 3x con la trasformazione di LVGL.
     * Richiede la memoria di LVGL in PSRAM (CONFIG_LV_USE_CLIB_MALLOC): con il pool interno da 64 KB blocca la grafica. */
    s_time = ui_new_label(s_idle_page, "--:--", &lv_font_montserrat_48, lv_color_white());
    lv_obj_set_size(s_time, 240, 56);
    lv_obj_set_style_text_align(s_time, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_pivot_x(s_time, 120, 0);
    lv_obj_set_style_transform_pivot_y(s_time, 28, 0);
    lv_obj_set_style_transform_scale(s_time, 768, 0);   /* 256 = 1x */
    lv_obj_align(s_time, LV_ALIGN_CENTER, 0, -26);

    /* temperatura, umidita' e pressione in piccolo in alto */
    s_flame = ui_thermo_flame_create(s_idle_page, LV_ALIGN_TOP_RIGHT, -12, 8);
    s_env = ui_new_label(s_idle_page, "", &lv_font_montserrat_28, lv_palette_darken(LV_PALETTE_GREY, 1));
    lv_obj_align(s_env, LV_ALIGN_TOP_MID, 0, 26);

    s_date = ui_new_label(s_idle_page, "", &lv_font_montserrat_28, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_align(s_date, LV_ALIGN_CENTER, 0, 66);

    /* cronometro / conto alla rovescia attivi: sotto la data */
    s_timer_lbl = ui_new_label(s_idle_page, "", &lv_font_montserrat_28, lv_palette_main(LV_PALETTE_AMBER));
    lv_obj_align(s_timer_lbl, LV_ALIGN_CENTER, 0, 104);
    lv_obj_add_flag(s_timer_lbl, LV_OBJ_FLAG_HIDDEN);

    s_next = ui_new_label(s_idle_page, "", &lv_font_montserrat_20, lv_palette_darken(LV_PALETTE_GREY, 1));
    lv_obj_align(s_next, LV_ALIGN_BOTTOM_MID, 0, -6);

    lv_timer_create(idle_timer_cb, 200, NULL);
}
