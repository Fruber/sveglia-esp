#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_attr.h"
#include "alarms.h"
#include "media.h"
#include "radios.h"
#include "ui_internal.h"

static lv_obj_t *s_list_page, *s_edit_page, *s_ring_page;
static lv_obj_t *s_row_time[ALARMS_MAX], *s_row_info[ALARMS_MAX], *s_row_sw[ALARMS_MAX];
static lv_obj_t *s_roll_h, *s_roll_m, *s_day_btn[7], *s_dd, *s_sw_en, *s_sl_vol, *s_vol_lbl;
static lv_obj_t *s_edit_title, *s_edit_msg;
static lv_obj_t *s_ring_time, *s_ring_name, *s_ring_title, *s_ring_snooze_btn, *s_ring_stop_btn;
static int s_edit_idx;

/* elenco delle sorgenti selezionabili nel menu a tendina */
#define MAX_UI_FILES 40
typedef struct {
    int type;            /* -1 = sorgente gia' salvata nella sveglia, 0 = radio, 1 = file */
    int radio_idx;
    char file[MEDIA_NAME_MAX];
} src_t;
static EXT_RAM_BSS_ATTR src_t s_src[1 + RADIOS_MAX + MAX_UI_FILES];   /* in PSRAM */
static int s_nsrc;
static EXT_RAM_BSS_ATTR char s_opts[4096];
static EXT_RAM_BSS_ATTR media_file_t s_ui_files[MAX_UI_FILES];
static char s_hours[3 * 24 + 1], s_mins[3 * 60 + 1];

static const char *DAY_ABBR[7] = {"Lun", "Mar", "Mer", "Gio", "Ven", "Sab", "Dom"};
static const char *DAY_INITIAL[7] = {"L", "M", "M", "G", "V", "S", "D"};

static void days_text(uint8_t mask, char *buf, size_t len)
{
    if (mask == 0) { snprintf(buf, len, "Una volta"); return; }
    if (mask == 0x7F) { snprintf(buf, len, "Ogni giorno"); return; }
    if (mask == 0x1F) { snprintf(buf, len, "Lun-Ven"); return; }
    buf[0] = 0;
    for (int d = 0; d < 7; d++) {
        if (mask & (1 << d)) {
            size_t used = strlen(buf);
            snprintf(buf + used, len - used, "%s%s", used ? " " : "", DAY_ABBR[d]);
        }
    }
}

/* ---------- lista ---------- */

static void refresh_rows(void)
{
    for (int i = 0; i < ALARMS_MAX; i++) {
        alarm_t a;
        if (!alarms_get(i, &a)) continue;
        char days[40];
        days_text(a.days, days, sizeof(days));
        lv_label_set_text_fmt(s_row_time[i], "%02d:%02d", a.hour, a.minute);
        lv_label_set_text_fmt(s_row_info[i], "%s\n%s", days, a.name[0] ? a.name : "(nessuna sorgente)");
        lv_color_t col = a.enabled ? lv_color_white() : lv_palette_main(LV_PALETTE_GREY);   /* sveglia spenta: grigio, su nero resta leggibile */
        lv_obj_set_style_text_color(s_row_time[i], col, 0);
        lv_obj_set_style_text_color(s_row_info[i], col, 0);
        if (a.enabled) lv_obj_add_state(s_row_sw[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_row_sw[i], LV_STATE_CHECKED);
    }
}

static void refresh_rows_cb(lv_event_t *e)
{
    refresh_rows();
}

/* ---------- modifica ---------- */

static void add_opt(size_t *pos, const char *kind, const char *name)
{
    if (*pos + MEDIA_NAME_MAX + 16 >= sizeof(s_opts)) return;
    *pos += snprintf(s_opts + *pos, sizeof(s_opts) - *pos, "%s%s: %s", *pos ? "\n" : "", kind, name);
}

static void open_edit(int idx)
{
    alarm_t a;
    if (!alarms_get(idx, &a)) return;
    s_edit_idx = idx;

    lv_label_set_text_fmt(s_edit_title, "Sveglia %d", idx + 1);
    lv_label_set_text(s_edit_msg, "");
    lv_roller_set_selected(s_roll_h, a.hour, LV_ANIM_OFF);
    lv_roller_set_selected(s_roll_m, a.minute, LV_ANIM_OFF);
    for (int d = 0; d < 7; d++) {
        if (a.days & (1 << d)) lv_obj_add_state(s_day_btn[d], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_day_btn[d], LV_STATE_CHECKED);
    }
    if (a.enabled) lv_obj_add_state(s_sw_en, LV_STATE_CHECKED);
    else lv_obj_remove_state(s_sw_en, LV_STATE_CHECKED);
    lv_slider_set_value(s_sl_vol, a.volume, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_vol_lbl, "%d%%", a.volume);

    /* menu sorgenti: prima gli MP3, poi le radio; la sorgente salvata e' selezionata, e se non esiste piu' compare in testa */
    size_t pos = 0;
    s_nsrc = 0;
    s_opts[0] = 0;
    int nf = media_list(s_ui_files, MAX_UI_FILES);
    int nr = radios_count();
    radio_t r;
    int sel = -1;
    for (int i = 0; i < nf && sel < 0; i++) {
        if (a.source == ALARM_SRC_FILE && strcmp(a.name, s_ui_files[i].name) == 0) sel = i;
    }
    for (int i = 0; i < nr && sel < 0; i++) {
        if (a.source == ALARM_SRC_RADIO && radios_get(i, &r) && strcmp(a.name, r.name) == 0) sel = nf + i;
    }
    bool orphan = a.name[0] && sel < 0;
    if (orphan) {
        s_src[s_nsrc++] = (src_t){.type = -1};
        add_opt(&pos, a.source == ALARM_SRC_RADIO ? "Radio" : "MP3", a.name);
    }
    for (int i = 0; i < nf; i++) {
        src_t s = {.type = 1, .radio_idx = -1};
        strlcpy(s.file, s_ui_files[i].name, sizeof(s.file));
        s_src[s_nsrc++] = s;
        add_opt(&pos, "MP3", s_ui_files[i].name);
    }
    for (int i = 0; i < nr; i++) {
        if (!radios_get(i, &r)) continue;
        s_src[s_nsrc++] = (src_t){.type = 0, .radio_idx = i};
        add_opt(&pos, "Radio", r.name);
    }
    if (s_nsrc == 0) add_opt(&pos, "Nessuna", "sorgente disponibile");
    lv_dropdown_set_options(s_dd, s_opts);
    lv_dropdown_set_selected(s_dd, orphan ? 0 : (sel >= 0 ? sel : 0));

    lv_screen_load(s_edit_page);
}

static void row_click_cb(lv_event_t *e)
{
    open_edit((int)(intptr_t)lv_event_get_user_data(e));
}

static void row_sw_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_t *sw = lv_event_get_target_obj(e);
    alarm_t a;
    if (!alarms_get(i, &a)) return;
    a.enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (alarms_set(i, &a) != ESP_OK) {   /* manca la sorgente: la si sceglie nella modifica */
        lv_obj_remove_state(sw, LV_STATE_CHECKED);
        open_edit(i);
        return;
    }
    refresh_rows();
}

static void vol_cb(lv_event_t *e)
{
    lv_label_set_text_fmt(s_vol_lbl, "%d%%", (int)lv_slider_get_value(s_sl_vol));
}

static void save_cb(lv_event_t *e)
{
    alarm_t a;
    if (!alarms_get(s_edit_idx, &a)) return;
    a.hour = (uint8_t)lv_roller_get_selected(s_roll_h);
    a.minute = (uint8_t)lv_roller_get_selected(s_roll_m);
    a.days = 0;
    for (int d = 0; d < 7; d++) {
        if (lv_obj_has_state(s_day_btn[d], LV_STATE_CHECKED)) a.days |= 1 << d;
    }
    a.enabled = lv_obj_has_state(s_sw_en, LV_STATE_CHECKED);
    a.volume = (uint8_t)lv_slider_get_value(s_sl_vol);

    uint32_t sel = lv_dropdown_get_selected(s_dd);
    if (s_nsrc > 0 && (int)sel < s_nsrc) {
        const src_t *s = &s_src[sel];
        radio_t r;
        if (s->type == 0 && radios_get(s->radio_idx, &r)) {
            a.source = ALARM_SRC_RADIO;
            strlcpy(a.name, r.name, sizeof(a.name));
            strlcpy(a.target, r.url, sizeof(a.target));
        } else if (s->type == 1) {
            a.source = ALARM_SRC_FILE;
            strlcpy(a.name, s->file, sizeof(a.name));
            strlcpy(a.target, s->file, sizeof(a.target));
        }   /* type == -1: resta la sorgente gia' salvata */
    }

    esp_err_t err = alarms_set(s_edit_idx, &a);
    if (err == ESP_ERR_INVALID_STATE) {
        lv_label_set_text(s_edit_msg, "Scegli una sorgente");
        return;
    } else if (err != ESP_OK) {
        lv_label_set_text(s_edit_msg, "Valori non validi");
        return;
    }
    refresh_rows();
    lv_screen_load(s_list_page);
}

static void to_list_cb(lv_event_t *e)
{
    lv_screen_load(s_list_page);
}

static lv_obj_t *make_roller(lv_obj_t *page, const char *opts, int x)
{
    lv_obj_t *r = lv_roller_create(page);
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_INFINITE);
    lv_roller_set_visible_row_count(r, 3);
    lv_obj_set_width(r, 84);
    lv_obj_set_style_text_font(r, &lv_font_montserrat_28, 0);
    lv_obj_set_scrollbar_mode(r, LV_SCROLLBAR_MODE_OFF);
    lv_obj_align(r, LV_ALIGN_TOP_LEFT, x, 64);
    return r;
}

static void build_edit(void)
{
    s_edit_page = ui_new_page();

    lv_obj_t *back = lv_button_create(s_edit_page);
    lv_obj_set_size(back, 110, 44);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, 8, 8);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_LEFT " Lista");
    lv_obj_center(bl);
    lv_obj_add_event_cb(back, to_list_cb, LV_EVENT_CLICKED, NULL);

    s_edit_title = ui_new_label(s_edit_page, "Sveglia", &lv_font_montserrat_28, lv_color_white());
    lv_obj_align(s_edit_title, LV_ALIGN_TOP_MID, 0, 12);

    for (int i = 0; i < 24; i++) snprintf(s_hours + i * 3, 4, "%02d\n", i);
    s_hours[3 * 24 - 1] = 0;
    for (int i = 0; i < 60; i++) snprintf(s_mins + i * 3, 4, "%02d\n", i);
    s_mins[3 * 60 - 1] = 0;
    s_roll_h = make_roller(s_edit_page, s_hours, 16);
    lv_obj_t *colon = ui_new_label(s_edit_page, ":", &lv_font_montserrat_28, lv_color_white());
    lv_obj_align(colon, LV_ALIGN_TOP_LEFT, 105, 104);
    s_roll_m = make_roller(s_edit_page, s_mins, 124);

    /* colonna destra */
    s_sw_en = lv_switch_create(s_edit_page);
    lv_obj_align(s_sw_en, LV_ALIGN_TOP_LEFT, 226, 66);
    lv_obj_t *en = ui_new_label(s_edit_page, "Attiva", &lv_font_montserrat_20, lv_color_white());
    lv_obj_align_to(en, s_sw_en, LV_ALIGN_OUT_RIGHT_MID, 10, 0);

    s_dd = lv_dropdown_create(s_edit_page);
    lv_obj_set_width(s_dd, 246);
    lv_obj_align(s_dd, LV_ALIGN_TOP_LEFT, 226, 108);
    lv_obj_set_scrollbar_mode(s_dd, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *vl = ui_new_label(s_edit_page, "Volume", &lv_font_montserrat_20, lv_color_white());
    lv_obj_align(vl, LV_ALIGN_TOP_LEFT, 226, 160);
    s_sl_vol = lv_slider_create(s_edit_page);
    lv_slider_set_range(s_sl_vol, 0, 100);
    lv_obj_set_size(s_sl_vol, 110, 14);
    lv_obj_align(s_sl_vol, LV_ALIGN_TOP_LEFT, 305, 166);
    lv_obj_add_event_cb(s_sl_vol, vol_cb, LV_EVENT_VALUE_CHANGED, NULL);
    s_vol_lbl = ui_new_label(s_edit_page, "60%", &lv_font_montserrat_20, lv_color_white());
    lv_obj_align(s_vol_lbl, LV_ALIGN_TOP_LEFT, 425, 160);

    for (int d = 0; d < 7; d++) {
        lv_obj_t *b = lv_button_create(s_edit_page);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CHECKABLE);
        lv_obj_set_size(b, 33, 36);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, 226 + d * 37, 198);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, DAY_INITIAL[d]);
        lv_obj_center(l);
        s_day_btn[d] = b;
    }

    s_edit_msg = ui_new_label(s_edit_page, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_RED));
    lv_obj_align(s_edit_msg, LV_ALIGN_TOP_LEFT, 16, 238);

    lv_obj_t *save = lv_button_create(s_edit_page);
    lv_obj_set_size(save, 120, 44);
    lv_obj_align(save, LV_ALIGN_TOP_RIGHT, -8, 8);
    lv_obj_t *sl = lv_label_create(save);
    lv_label_set_text(sl, LV_SYMBOL_OK " Salva");
    lv_obj_center(sl);
    lv_obj_add_event_cb(save, save_cb, LV_EVENT_CLICKED, NULL);

    ui_nav_add(s_edit_page, 3);   /* la modifica fa parte delle sveglie: icona verde, ma senza swipe */
}

/* ---------- sveglia in corso ---------- */

static void ring_snooze_cb(lv_event_t *e)
{
    alarms_snooze();   /* la pagina resta aperta con il conto alla rovescia */
    ui_alarm_tick();
}

static void ring_stop_cb(lv_event_t *e)
{
    alarms_dismiss();
    lv_screen_load(ui_main_page());
}

static void build_ring(void)
{
    s_ring_page = ui_new_page();
    s_ring_title = ui_new_label(s_ring_page, LV_SYMBOL_BELL " Sveglia", &lv_font_montserrat_28, lv_palette_main(LV_PALETTE_ORANGE));
    lv_obj_align(s_ring_title, LV_ALIGN_TOP_MID, 0, 16);
    s_ring_time = ui_new_label(s_ring_page, "--:--", &lv_font_montserrat_48, lv_color_white());
    lv_obj_align(s_ring_time, LV_ALIGN_TOP_MID, 0, 70);
    s_ring_name = ui_new_label(s_ring_page, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_set_width(s_ring_name, 440);
    lv_label_set_long_mode(s_ring_name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(s_ring_name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_ring_name, LV_ALIGN_TOP_MID, 0, 140);

    lv_obj_t *sn = lv_button_create(s_ring_page);
    lv_obj_set_size(sn, 210, 84);
    s_ring_snooze_btn = sn;
    lv_obj_align(sn, LV_ALIGN_BOTTOM_LEFT, 12, -16);
    lv_obj_t *sl = lv_label_create(sn);
    lv_label_set_text_fmt(sl, "Snooze %d min", ALARM_SNOOZE_MIN);
    lv_obj_set_style_text_font(sl, &lv_font_montserrat_20, 0);
    lv_obj_center(sl);
    lv_obj_add_event_cb(sn, ring_snooze_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *st = lv_button_create(s_ring_page);
    lv_obj_set_size(st, 210, 84);
    s_ring_stop_btn = st;
    lv_obj_align(st, LV_ALIGN_BOTTOM_RIGHT, -12, -16);
    lv_obj_set_style_bg_color(st, lv_palette_main(LV_PALETTE_RED), 0);
    lv_obj_t *stl = lv_label_create(st);
    lv_label_set_text(stl, LV_SYMBOL_STOP " Stop");
    lv_obj_set_style_text_font(stl, &lv_font_montserrat_20, 0);
    lv_obj_center(stl);
    lv_obj_add_event_cb(st, ring_stop_cb, LV_EVENT_CLICKED, NULL);
}

void ui_alarm_tick(void)
{
    if (!s_ring_page) return;
    alarm_state_t st = alarms_state();
    if (st == ALARM_IDLE) {
        if (lv_screen_active() == s_ring_page) lv_screen_load(ui_main_page());   /* fermata da web o terminata */
        return;
    }

    alarm_t a;
    if (alarms_get(alarms_ringing_index(), &a)) lv_label_set_text(s_ring_name, a.name);

    if (st == ALARM_RINGING) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        lv_label_set_text_fmt(s_ring_time, "%02d:%02d", tm.tm_hour, tm.tm_min);
        lv_label_set_text(s_ring_title, LV_SYMBOL_BELL " Sveglia");
        lv_obj_remove_flag(s_ring_snooze_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(s_ring_stop_btn, LV_ALIGN_BOTTOM_RIGHT, -12, -16);
    } else {   /* snooze: conto alla rovescia mm:ss, resta solo Stop */
        int rem = alarms_snooze_remaining();
        lv_label_set_text_fmt(s_ring_time, "%02d:%02d", rem / 60, rem % 60);
        lv_label_set_text(s_ring_title, LV_SYMBOL_BELL " Snooze: riprende tra");
        lv_obj_add_flag(s_ring_snooze_btn, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(s_ring_stop_btn, LV_ALIGN_BOTTOM_MID, 0, -16);
    }
    if (lv_screen_active() != s_ring_page) lv_screen_load(s_ring_page);
}

/* ---------- costruzione ---------- */

void ui_alarm_build(lv_obj_t *list_page)
{
    s_list_page = list_page;
    ui_add_title(list_page, "Sveglie");

    /* area scorrevole in verticale tra il titolo e la barra dei richiami (la barra delle scorrimento resta nascosta) */
    lv_obj_t *cont = lv_obj_create(list_page);
    lv_obj_remove_style_all(cont);
    lv_obj_set_size(cont, 464, 214);
    lv_obj_align(cont, LV_ALIGN_TOP_LEFT, 8, 48);
    lv_obj_add_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(cont, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(cont, LV_SCROLLBAR_MODE_OFF);

    for (int i = 0; i < ALARMS_MAX; i++) {
        lv_obj_t *row = lv_button_create(cont);
        lv_obj_set_size(row, 464, 62);
        lv_obj_align(row, LV_ALIGN_TOP_LEFT, 0, i * 68);
        /* solo contorno blu, sfondo nero (come i pulsanti della barra) */
        lv_obj_set_style_bg_color(row, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(row, lv_palette_main(LV_PALETTE_BLUE), 0);
        lv_obj_set_style_border_width(row, 2, 0);
        lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_set_style_outline_width(row, 0, 0);
        lv_obj_set_style_bg_color(row, lv_palette_darken(LV_PALETTE_BLUE, 4), LV_STATE_PRESSED);
        lv_obj_add_event_cb(row, row_click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        s_row_time[i] = lv_label_create(row);
        lv_obj_set_style_text_font(s_row_time[i], &lv_font_montserrat_28, 0);
        lv_obj_align(s_row_time[i], LV_ALIGN_LEFT_MID, 4, 0);

        s_row_info[i] = lv_label_create(row);
        lv_obj_set_size(s_row_info[i], 250, 48);   /* altezza fissa: 2 righe, il resto e' troncato con "..." */
        lv_label_set_long_mode(s_row_info[i], LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(s_row_info[i], &lv_font_montserrat_20, 0);
        lv_obj_align(s_row_info[i], LV_ALIGN_LEFT_MID, 100, 0);

        s_row_sw[i] = lv_switch_create(row);
        lv_obj_set_size(s_row_sw[i], 58, 30);
        lv_obj_align(s_row_sw[i], LV_ALIGN_RIGHT_MID, -2, 0);
        lv_obj_add_event_cb(s_row_sw[i], row_sw_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
    }
    lv_obj_add_event_cb(list_page, refresh_rows_cb, LV_EVENT_SCREEN_LOAD_START, NULL);

    build_edit();
    build_ring();
    refresh_rows();
}
