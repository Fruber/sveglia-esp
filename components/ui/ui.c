#include "ui.h"
#include "ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_attr.h"
#include "audio.h"
#include "bme280.h"
#include "board.h"
#include "esp_lvgl_port.h"
#include "icons.h"
#include "icons_env.h"
#include "led.h"
#include "lvgl.h"
#include "media.h"
#include "net.h"
#include "radios.h"

static lv_obj_t *s_main, *s_page_radio, *s_page_led, *s_page_alarm, *s_page_timer, *s_page_thermo, *s_page_settings;
static lv_obj_t *s_timer_lbl;   /* conteggi attivi, sotto la riga della stazione */
static lv_obj_t *s_flame, *s_env, *s_env_val[3], *s_time, *s_date, *s_wifi, *s_radio_info, *s_vol_label, *s_vol_slider;
static lv_obj_t *s_sl_h, *s_sl_s, *s_sl_v, *s_preview;
static lv_obj_t *s_radio_icon, *s_led_icon, *s_list_radio;
static lv_obj_t *s_rvol_slider, *s_rvol_label;   /* volume della pagina Radio */
static char s_now_name[48];            /* nome di cio' che e' in riproduzione */
static int s_sel_radio;                /* stazione scelta (usata dall'interruttore Radio) */

static const char *DAYS[] = {"Domenica", "Lunedi'", "Martedi'", "Mercoledi'", "Giovedi'", "Venerdi'", "Sabato"};
static const char *MONTHS[] = {"gen", "feb", "mar", "apr", "mag", "giu", "lug", "ago", "set", "ott", "nov", "dic"};

/* ---------- utilita' ---------- */

static lv_obj_t *new_page(void)
{
    lv_obj_t *p = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(p, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(p, 0, 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(p, LV_SCROLLBAR_MODE_OFF);
    return p;
}

static lv_obj_t *new_label(lv_obj_t *parent, const char *txt, const lv_font_t *font, lv_color_t col)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, col, 0);
    return l;
}

/* ---------- navigazione: barra dei richiami e swipe ---------- */

#define NPAGES 7
static lv_obj_t *s_pages[NPAGES];   /* Home, Radio, LED, Sveglie, Timer, Termostato, Impostazioni: ordine della barra e dello swipe */
static const lv_image_dsc_t *NAV_ICONS[NPAGES] = {&icon_home_40, &icon_radio_40, &icon_lightbulb_40, &icon_alarm_40,
                                                  &icon_timer_40, &icon_heat_40, &icon_settings_40};

static int page_index(lv_obj_t *scr)
{
    for (int i = 0; i < NPAGES; i++) {
        if (s_pages[i] == scr) return i;
    }
    return -1;
}

/* cambio pagina secco, senza transizione: nasconde i tempi di ridisegno */
static void nav_go(int from, int to)
{
    if (to < 0 || to >= NPAGES) return;
    if (lv_screen_active() != s_pages[to]) lv_screen_load(s_pages[to]);
}

static void nav_btn_cb(lv_event_t *e)
{
    intptr_t ud = (intptr_t)lv_event_get_user_data(e);
    nav_go((int)(ud >> 8), (int)(ud & 0xFF));
}

/* swipe: a sinistra la pagina successiva, a destra la precedente */
static void gesture_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    int cur = page_index(lv_screen_active());
    if (cur < 0) return;
    if (dir == LV_DIR_LEFT && cur < NPAGES - 1) nav_go(cur, cur + 1);
    else if (dir == LV_DIR_RIGHT && cur > 0) nav_go(cur, cur - 1);
}

void ui_nav_add(lv_obj_t *page, int active)
{
    const int w = 64, h = 48, gap = 3;   /* 7 pulsanti su tutta la larghezza: 7*64 + 6*3 = 466 */
    for (int i = 0; i < NPAGES; i++) {
        lv_obj_t *b = lv_button_create(page);
        lv_obj_set_size(b, w, h);
        lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 7 + i * (w + gap), -6);
        /* solo contorno blu, sfondo nero */
        lv_obj_set_style_bg_color(b, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(b, lv_palette_main(LV_PALETTE_BLUE), 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(b, 10, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_outline_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_palette_darken(LV_PALETTE_BLUE, 4), LV_STATE_PRESSED);
        lv_obj_add_event_cb(b, nav_btn_cb, LV_EVENT_CLICKED, (void *)(intptr_t)((active << 8) | i));

        lv_obj_t *img = lv_image_create(b);
        lv_image_set_src(img, NAV_ICONS[i]);
        lv_obj_set_style_image_recolor(img, i == active ? lv_palette_main(LV_PALETTE_GREEN) : lv_color_white(), 0);
        lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
        lv_obj_center(img);
    }
}

static void add_title(lv_obj_t *page, const char *title)
{
    lv_obj_t *t = new_label(page, title, &lv_font_montserrat_28, lv_color_white());
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 8);
}

/* accesso alle utilita' da ui_alarm.c */
lv_obj_t *ui_new_page(void) { return new_page(); }
lv_obj_t *ui_new_label(lv_obj_t *parent, const char *txt, const lv_font_t *font, lv_color_t col)
{
    return new_label(parent, txt, font, col);
}
void ui_add_title(lv_obj_t *page, const char *title) { add_title(page, title); }
lv_obj_t *ui_main_page(void) { return s_main; }

/* ---------- pagina principale ---------- */

static void set_icon_state(lv_obj_t *icon, bool on)
{
    lv_obj_set_style_image_recolor(icon, lv_palette_main(on ? LV_PALETTE_GREEN : LV_PALETTE_GREY), 0);
}

/* le icone seguono lo stato reale (la riproduzione puo' partire anche dalla pagina Radio o da una sveglia) */
static void update_icons(void)
{
    audio_state_t st = audio_get_state();
    bool active = st == AUDIO_CONNECTING || st == AUDIO_BUFFERING || st == AUDIO_PLAYING;
    set_icon_state(s_radio_icon, active);
    set_icon_state(s_led_icon, led_is_enabled());
    /* il volume si vede solo quando un audio e' attivo */
    if (active) {
        lv_obj_remove_flag(s_vol_slider, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_vol_label, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_vol_slider, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_vol_label, LV_OBJ_FLAG_HIDDEN);
    }
}

static void radio_icon_cb(lv_event_t *e)
{
    audio_state_t st = audio_get_state();
    bool active = st == AUDIO_CONNECTING || st == AUDIO_BUFFERING || st == AUDIO_PLAYING;
    radio_t r;
    if (!active && radios_get(s_sel_radio, &r)) {
        strlcpy(s_now_name, r.name, sizeof(s_now_name));
        audio_play_url(r.url);
    } else {
        audio_stop();
    }
    update_icons();
}

static void led_icon_cb(lv_event_t *e)
{
    led_set_enabled(!led_is_enabled());
    update_icons();
}

static void sync_volume(void)
{
    int v = audio_get_volume();
    lv_slider_set_value(s_vol_slider, v, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_vol_label, "%d%%", v);
    lv_slider_set_value(s_rvol_slider, v, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_rvol_label, "%d%%", v);
}

static void vol_cb(lv_event_t *e)
{
    int v = (int)lv_slider_get_value(lv_event_get_target_obj(e));
    lv_label_set_text_fmt(s_vol_label, "%d%%", v);
    lv_label_set_text_fmt(s_rvol_label, "%d%%", v);
    audio_set_volume(v);
}

/* slider verticale a sinistra con la percentuale sotto (stessa posizione su Home e Radio) */
static void make_volume(lv_obj_t *page, lv_obj_t **slider, lv_obj_t **label)
{
    lv_obj_t *vol = lv_slider_create(page);
    lv_slider_set_range(vol, 0, 100);
    lv_slider_set_value(vol, audio_get_volume(), LV_ANIM_OFF);
    lv_obj_set_size(vol, 30, 140);
    lv_obj_align(vol, LV_ALIGN_TOP_LEFT, 15, 78);
    lv_obj_add_event_cb(vol, vol_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_remove_flag(vol, LV_OBJ_FLAG_GESTURE_BUBBLE);   /* trascinare lo slider non cambia pagina */
    lv_obj_t *l = new_label(page, "", &lv_font_montserrat_20, lv_color_white());
    lv_label_set_text_fmt(l, "%d%%", audio_get_volume());
    lv_obj_set_width(l, 60);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, 228);
    *slider = vol;
    *label = l;
}

/* aggiorna il testo solo se cambia: lv_label_set_text invalida sempre l'area, e ogni ridisegno costa CPU (e disturba l'audio) */
static void set_text_if_changed(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0) lv_label_set_text(label, text);
}

static void clock_tick(lv_timer_t *t)
{
    char buf[64];
    if (net_time_valid()) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
        set_text_if_changed(s_time, buf);
        snprintf(buf, sizeof(buf), "%s %d %s %d", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon], tm.tm_year + 1900);
        set_text_if_changed(s_date, buf);
    } else {
        set_text_if_changed(s_time, "--:--");
        if (net_prov_active()) {
            snprintf(buf, sizeof(buf), "WiFi: %s  PoP %s", net_prov_service_name(), net_prov_pop());
            set_text_if_changed(s_date, buf);
        } else {
            set_text_if_changed(s_date, net_is_connected() ? "sincronizzazione ora..." : "ora non disponibile");
        }
    }
    float te, hu, pr;
    if (bme280_get(&te, &hu, &pr)) {
        /* il printf di LVGL non supporta %f: si stampano interi (decimi di grado) */
        int t10 = (int)(te * 10 + (te < 0 ? -0.5f : 0.5f));
        snprintf(buf, sizeof(buf), "%s%d.%d", t10 < 0 ? "-" : "", abs(t10) / 10, abs(t10) % 10);
        set_text_if_changed(s_env_val[0], buf);
        snprintf(buf, sizeof(buf), "%d", (int)(hu + 0.5f));
        set_text_if_changed(s_env_val[1], buf);
        snprintf(buf, sizeof(buf), "%d", (int)(pr + 0.5f));
        set_text_if_changed(s_env_val[2], buf);
        lv_obj_remove_flag(s_env, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_env, LV_OBJ_FLAG_HIDDEN);
    }
    /* il nome si vede solo durante la riproduzione (niente "Audio fermo") */
    if (audio_get_state() == AUDIO_PLAYING) {
        snprintf(buf, sizeof(buf), LV_SYMBOL_AUDIO " %.40s", s_now_name);
        set_text_if_changed(s_radio_info, buf);
        lv_obj_remove_flag(s_radio_info, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_radio_info, LV_OBJ_FLAG_HIDDEN);
    }
    if (ui_timer_summary(buf, sizeof(buf))) {
        set_text_if_changed(s_timer_lbl, buf);
        lv_obj_remove_flag(s_timer_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_timer_lbl, LV_OBJ_FLAG_HIDDEN);
    }
    update_icons();
    set_text_if_changed(s_wifi, net_is_connected() ? LV_SYMBOL_WIFI : LV_SYMBOL_WARNING);
    ui_thermo_flame_update(s_flame);
    ui_alarm_tick();
}

/* icona cliccabile (area di tocco piu' grande dell'immagine), grigia = disattivata, verde = attiva */
static lv_obj_t *make_toggle_icon(lv_obj_t *parent, const lv_image_dsc_t *src, int x, lv_event_cb_t cb)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 52, 44);
    lv_obj_align(box, LV_ALIGN_TOP_LEFT, x, 4);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(box, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *img = lv_image_create(box);
    lv_image_set_src(img, src);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    set_icon_state(img, false);
    lv_obj_center(img);
    return img;
}

static void build_main(void)
{
    /* barra superiore: radio e LED a sinistra, WiFi a destra */
    s_radio_icon = make_toggle_icon(s_main, &icon_radio_32, 8, radio_icon_cb);
    s_led_icon = make_toggle_icon(s_main, &icon_lightbulb_32, 64, led_icon_cb);
    s_wifi = new_label(s_main, LV_SYMBOL_WARNING, &lv_font_montserrat_28, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_align(s_wifi, LV_ALIGN_TOP_RIGHT, -12, 8);
    s_flame = ui_thermo_flame_create(s_main, LV_ALIGN_TOP_RIGHT, -54, 8);

    /* ora ingrandita 2x (font 48 + trasformazione), centrata nell'area a sinistra del volume */
    s_time = new_label(s_main, "--:--", &lv_font_montserrat_48, lv_color_white());
    lv_obj_set_size(s_time, 240, 56);
    lv_obj_set_style_text_align(s_time, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_transform_pivot_x(s_time, 120, 0);
    lv_obj_set_style_transform_pivot_y(s_time, 28, 0);
    lv_obj_set_style_transform_scale(s_time, 512, 0);
    lv_obj_align(s_time, LV_ALIGN_TOP_MID, 0, 64);

    /* sensore: tre righe "icona + valore" (temperatura, umidita', pressione) centrate a destra dell'ora */
    s_env = lv_obj_create(s_main);
    lv_obj_remove_style_all(s_env);
    lv_obj_set_size(s_env, 90, 180);
    lv_obj_align(s_env, LV_ALIGN_TOP_RIGHT, 0, 80);
    lv_obj_remove_flag(s_env, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(s_env, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_env, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_env, 10, 0);
    static const lv_image_dsc_t *const env_icons[3] = {&icon_temp_28, &icon_hum_28, &icon_press_28};
    static const char *const env_units[3] = {"C", "%", "hPa"};
    for (int i = 0; i < 3; i++) {
        /* un blocco per misura: sopra icona e unita' di misura, sotto il valore */
        lv_obj_t *blk = lv_obj_create(s_env);
        lv_obj_remove_style_all(blk);
        lv_obj_set_size(blk, 84, LV_SIZE_CONTENT);
        lv_obj_remove_flag(blk, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(blk, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(blk, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *row = lv_obj_create(blk);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);   /* icona e unita' a sinistra nel blocco */
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 4, 0);
        lv_obj_t *img = lv_image_create(row);
        lv_image_set_src(img, env_icons[i]);
        lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
        lv_obj_set_style_image_recolor(img, lv_palette_main(LV_PALETTE_LIGHT_BLUE), 0);
        new_label(row, env_units[i], &lv_font_montserrat_14, lv_palette_main(LV_PALETTE_GREY));
        s_env_val[i] = new_label(blk, "", &lv_font_montserrat_20, lv_color_white());
        lv_obj_set_width(s_env_val[i], LV_PCT(100));
        lv_obj_set_style_text_align(s_env_val[i], LV_TEXT_ALIGN_CENTER, 0);   /* valore centrato */
    }
    lv_obj_add_flag(s_env, LV_OBJ_FLAG_HIDDEN);

    s_date = new_label(s_main, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_set_width(s_date, 440);
    lv_obj_set_style_text_align(s_date, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_date, LV_ALIGN_TOP_MID, 0, 148);

    s_radio_info = new_label(s_main, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_LIGHT_BLUE));
    lv_obj_set_width(s_radio_info, 440);
    lv_label_set_long_mode(s_radio_info, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(s_radio_info, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_radio_info, LV_ALIGN_TOP_MID, 0, 182);

    /* cronometro / conto alla rovescia attivi: sotto la riga della stazione */
    s_timer_lbl = new_label(s_main, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_AMBER));
    lv_obj_set_width(s_timer_lbl, 300);
    lv_obj_set_style_text_align(s_timer_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_timer_lbl, LV_ALIGN_TOP_MID, 0, 214);
    lv_obj_add_flag(s_timer_lbl, LV_OBJ_FLAG_HIDDEN);

    /* volume: visibile solo con audio attivo */
    make_volume(s_main, &s_vol_slider, &s_vol_label);

    lv_timer_create(clock_tick, 1000, NULL);
    clock_tick(NULL);
}

/* ---------- pagina LED ---------- */

static void color_cb(lv_event_t *e)
{
    lv_color_t c = lv_color_hsv_to_rgb(lv_slider_get_value(s_sl_h), lv_slider_get_value(s_sl_s), lv_slider_get_value(s_sl_v));
    lv_obj_set_style_bg_color(s_preview, c, 0);
    led_set_color(c.red, c.green, c.blue);
}

static lv_obj_t *color_slider(lv_obj_t *page, const char *name, int32_t max, int32_t init, int y)
{
    lv_obj_t *l = new_label(page, name, &lv_font_montserrat_20, lv_color_white());
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 30, y);
    lv_obj_t *sl = lv_slider_create(page);
    lv_slider_set_range(sl, 0, max);
    lv_slider_set_value(sl, init, LV_ANIM_OFF);
    lv_obj_set_size(sl, 260, 14);
    lv_obj_align(sl, LV_ALIGN_TOP_LEFT, 190, y + 6);
    lv_obj_add_event_cb(sl, color_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_remove_flag(sl, LV_OBJ_FLAG_GESTURE_BUBBLE);   /* trascinare lo slider non cambia pagina */
    return sl;
}

static void build_led(void)
{
    add_title(s_page_led, "LED");
    s_preview = lv_obj_create(s_page_led);
    lv_obj_set_size(s_preview, 420, 36);
    lv_obj_align(s_preview, LV_ALIGN_TOP_MID, 0, 70);
    lv_obj_set_style_border_width(s_preview, 0, 0);
    lv_obj_remove_flag(s_preview, LV_OBJ_FLAG_SCROLLABLE);
    uint8_t r, g, b;
    led_get_color(&r, &g, &b);
    lv_obj_set_style_bg_color(s_preview, lv_color_make(r, g, b), 0);
    lv_color_hsv_t hsv = lv_color_rgb_to_hsv(r, g, b);
    s_sl_h = color_slider(s_page_led, "Tonalita'", 359, hsv.h, 130);
    s_sl_s = color_slider(s_page_led, "Saturaz.", 100, hsv.s, 180);
    s_sl_v = color_slider(s_page_led, "Luminos.", 100, hsv.v, 230);
}

/* ---------- pagina Radio: stazioni e file MP3 ---------- */

static void play_radio_cb(lv_event_t *e)
{
    radio_t r;
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (!radios_get(i, &r)) return;
    s_sel_radio = i;
    strlcpy(s_now_name, r.name, sizeof(s_now_name));
    audio_play_url(r.url);
}

static void stop_cb(lv_event_t *e)
{
    audio_stop();
}

/* ricostruisce la lista ogni volta che la pagina viene mostrata (il web puo' averla cambiata) */
static void refresh_lists_cb(lv_event_t *e)
{
    lv_obj_clean(s_list_radio);
    radio_t r;
    for (int i = 0, n = radios_count(); i < n; i++) {
        if (!radios_get(i, &r)) continue;
        lv_obj_t *b = lv_list_add_button(s_list_radio, LV_SYMBOL_AUDIO, r.name);
        lv_obj_add_event_cb(b, play_radio_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    if (radios_count() == 0) lv_list_add_text(s_list_radio, "Nessuna stazione");
}

static void sync_volume_cb(lv_event_t *e)
{
    sync_volume();
}

static void build_radio(void)
{
    add_title(s_page_radio, "Radio");
    lv_obj_t *t = new_label(s_page_radio, "Stazioni", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 70, 58);
    s_list_radio = lv_list_create(s_page_radio);
    lv_obj_set_size(s_list_radio, 392, 166);
    lv_obj_align(s_list_radio, LV_ALIGN_TOP_LEFT, 70, 84);
    lv_obj_set_scrollbar_mode(s_list_radio, LV_SCROLLBAR_MODE_OFF);

    make_volume(s_page_radio, &s_rvol_slider, &s_rvol_label);

    lv_obj_t *stop = lv_button_create(s_page_radio);
    lv_obj_set_size(stop, 104, 40);
    lv_obj_align(stop, LV_ALIGN_TOP_RIGHT, -8, 6);
    lv_obj_t *sl = lv_label_create(stop);
    lv_label_set_text(sl, LV_SYMBOL_STOP " Stop");
    lv_obj_center(sl);
    lv_obj_add_event_cb(stop, stop_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_page_radio, refresh_lists_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(s_page_radio, sync_volume_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(s_main, sync_volume_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
}

void ui_init(void)
{
    lvgl_port_lock(0);
    lv_display_t *disp = board_display();
    lv_theme_t *th = lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_BLUE), lv_palette_main(LV_PALETTE_RED),
                                           true, LV_FONT_DEFAULT);
    lv_display_set_theme(disp, th);

    s_main = new_page();
    s_page_radio = new_page();
    s_page_led = new_page();
    s_page_alarm = new_page();
    s_page_timer = new_page();
    s_page_thermo = new_page();
    s_page_settings = new_page();
    s_pages[0] = s_main;
    s_pages[1] = s_page_radio;
    s_pages[2] = s_page_led;
    s_pages[3] = s_page_alarm;
    s_pages[4] = s_page_timer;
    s_pages[5] = s_page_thermo;
    s_pages[6] = s_page_settings;

    build_main();
    build_radio();
    build_led();
    ui_alarm_build(s_page_alarm);
    ui_timer_build(s_page_timer);
    ui_thermo_build(s_page_thermo);
    ui_settings_build(s_page_settings);
    ui_idle_build();

    /* barra dei richiami e swipe su tutte le pagine (la pagina di inattivita' e quella di sveglia in corso ne sono prive) */
    for (int i = 0; i < NPAGES; i++) {
        ui_nav_add(s_pages[i], i);
        lv_obj_add_event_cb(s_pages[i], gesture_cb, LV_EVENT_GESTURE, NULL);
    }

    lv_screen_load(s_main);
    lvgl_port_unlock();
}
