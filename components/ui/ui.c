#include "ui.h"
#include "ui_internal.h"
#include <string.h>
#include <time.h>
#include "audio.h"
#include "board.h"
#include "esp_lvgl_port.h"
#include "led.h"
#include "lvgl.h"
#include "media.h"
#include "net.h"
#include "radios.h"

static lv_obj_t *s_main, *s_page_radio, *s_page_led, *s_page_alarm, *s_page_settings;
static lv_obj_t *s_time, *s_date, *s_wifi, *s_radio_info, *s_vol_label;
static lv_obj_t *s_sl_h, *s_sl_s, *s_sl_v, *s_preview;
static lv_obj_t *s_radio_sw, *s_list_radio, *s_list_mp3;
static char s_now_name[48];            /* nome di cio' che e' in riproduzione */
static int s_sel_radio;                /* stazione scelta (usata dall'interruttore Radio) */
static media_file_t s_files[MEDIA_MAX_FILES];
static int s_nfiles;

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

static void goto_cb(lv_event_t *e)
{
    lv_screen_load((lv_obj_t *)lv_event_get_user_data(e));
}

static lv_obj_t *new_button(lv_obj_t *parent, const char *txt, int w, int h, lv_obj_t *target)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, goto_cb, LV_EVENT_CLICKED, target);
    return b;
}

static void add_back(lv_obj_t *page, const char *title)
{
    lv_obj_t *b = new_button(page, LV_SYMBOL_LEFT " Home", 110, 44, s_main);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 8, 8);
    lv_obj_t *t = new_label(page, title, &lv_font_montserrat_28, lv_color_white());
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 12);
}

/* accesso alle utilita' da ui_alarm.c */
lv_obj_t *ui_new_page(void) { return new_page(); }
lv_obj_t *ui_new_label(lv_obj_t *parent, const char *txt, const lv_font_t *font, lv_color_t col)
{
    return new_label(parent, txt, font, col);
}
void ui_add_back(lv_obj_t *page, const char *title) { add_back(page, title); }
lv_obj_t *ui_main_page(void) { return s_main; }

/* ---------- pagina principale ---------- */

static void radio_sw_cb(lv_event_t *e)
{
    bool on = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    radio_t r;
    if (on && radios_get(s_sel_radio, &r)) {
        strlcpy(s_now_name, r.name, sizeof(s_now_name));
        audio_play_url(r.url);
    } else {
        audio_stop();
        if (on) lv_obj_remove_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);   /* nessuna stazione */
    }
}

static void led_sw_cb(lv_event_t *e)
{
    led_set_enabled(lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
}

static void vol_cb(lv_event_t *e)
{
    lv_label_set_text_fmt(s_vol_label, LV_SYMBOL_VOLUME_MAX " %d%%", (int)lv_slider_get_value(lv_event_get_target_obj(e)));
    audio_set_volume((int)lv_slider_get_value(lv_event_get_target_obj(e)));
}

static void clock_tick(lv_timer_t *t)
{
    if (net_time_valid()) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        lv_label_set_text_fmt(s_time, "%02d:%02d", tm.tm_hour, tm.tm_min);
        lv_label_set_text_fmt(s_date, "%s %d %s %d", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon], tm.tm_year + 1900);
    } else {
        lv_label_set_text(s_time, "--:--");
        if (net_prov_active()) {
            lv_label_set_text_fmt(s_date, "WiFi: %s  PoP %s", net_prov_service_name(), net_prov_pop());
        } else {
            lv_label_set_text(s_date, net_is_connected() ? "sincronizzazione ora..." : "ora non disponibile");
        }
    }
    audio_state_t st = audio_get_state();
    switch (st) {
    case AUDIO_CONNECTING: lv_label_set_text_fmt(s_radio_info, "Connessione: %s", s_now_name); break;
    case AUDIO_BUFFERING:  lv_label_set_text_fmt(s_radio_info, "Buffering: %s", s_now_name); break;
    case AUDIO_PLAYING:    lv_label_set_text_fmt(s_radio_info, LV_SYMBOL_AUDIO " %s", s_now_name); break;
    case AUDIO_ERROR:      lv_label_set_text_fmt(s_radio_info, "Errore: %s", s_now_name); break;
    default:               lv_label_set_text(s_radio_info, "Audio fermo"); break;
    }
    /* l'interruttore segue lo stato reale (la riproduzione puo' partire anche dalla pagina Radio) */
    bool active = st == AUDIO_CONNECTING || st == AUDIO_BUFFERING || st == AUDIO_PLAYING;
    if (active != lv_obj_has_state(s_radio_sw, LV_STATE_CHECKED)) {
        if (active) lv_obj_add_state(s_radio_sw, LV_STATE_CHECKED);
        else lv_obj_remove_state(s_radio_sw, LV_STATE_CHECKED);
    }
    lv_label_set_text(s_wifi, net_is_connected() ? LV_SYMBOL_WIFI : LV_SYMBOL_WARNING);
    ui_alarm_tick();
}

static lv_obj_t *labeled_switch(lv_obj_t *parent, const char *name, bool on, lv_event_cb_t cb, int x, int y)
{
    lv_obj_t *sw = lv_switch_create(parent);
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_align(sw, LV_ALIGN_TOP_LEFT, x, y);
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t *l = new_label(parent, name, &lv_font_montserrat_20, lv_color_white());
    lv_obj_align_to(l, sw, LV_ALIGN_OUT_RIGHT_MID, 10, 0);
    return sw;
}

static void build_main(void)
{
    s_time = new_label(s_main, "--:--", &lv_font_montserrat_48, lv_color_white());
    lv_obj_align(s_time, LV_ALIGN_TOP_MID, 0, 8);
    s_date = new_label(s_main, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_align(s_date, LV_ALIGN_TOP_MID, 0, 66);
    s_wifi = new_label(s_main, LV_SYMBOL_WARNING, &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_align(s_wifi, LV_ALIGN_TOP_RIGHT, -12, 10);

    s_radio_info = new_label(s_main, "Audio fermo", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_LIGHT_BLUE));
    lv_obj_set_width(s_radio_info, 440);
    lv_label_set_long_mode(s_radio_info, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(s_radio_info, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_radio_info, LV_ALIGN_TOP_MID, 0, 104);

    s_radio_sw = labeled_switch(s_main, "Radio", false, radio_sw_cb, 40, 144);
    labeled_switch(s_main, "LED", led_is_enabled(), led_sw_cb, 260, 144);

    s_vol_label = new_label(s_main, LV_SYMBOL_VOLUME_MAX " 50%", &lv_font_montserrat_20, lv_color_white());
    lv_obj_align(s_vol_label, LV_ALIGN_TOP_LEFT, 40, 192);
    lv_obj_t *vol = lv_slider_create(s_main);
    lv_slider_set_range(vol, 0, 100);
    lv_slider_set_value(vol, 50, LV_ANIM_OFF);
    lv_obj_set_size(vol, 270, 14);
    lv_obj_align(vol, LV_ALIGN_TOP_LEFT, 170, 198);
    lv_obj_add_event_cb(vol, vol_cb, LV_EVENT_VALUE_CHANGED, NULL);

    const int w = 112, h = 48, y = -14, gap = 5;
    const char *names[4] = {"Radio", "LED", "Sveglia", LV_SYMBOL_SETTINGS " Impost."};
    lv_obj_t *targets[4] = {s_page_radio, s_page_led, s_page_alarm, s_page_settings};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *b = new_button(s_main, names[i], w, h, targets[i]);
        lv_obj_set_style_pad_hor(b, 4, 0);
        lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, 8 + i * (w + gap), y);
    }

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
    return sl;
}

static void build_led(void)
{
    add_back(s_page_led, "LED");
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

static void play_file_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_nfiles) return;
    char path[MEDIA_NAME_MAX + sizeof(MEDIA_DIR) + 2];
    media_path(s_files[i].name, path, sizeof(path));
    strlcpy(s_now_name, s_files[i].name, sizeof(s_now_name));
    audio_play_file(path);
}

static void stop_cb(lv_event_t *e)
{
    audio_stop();
}

/* ricostruisce le liste ogni volta che la pagina viene mostrata (web e SD possono averle cambiate) */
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

    lv_obj_clean(s_list_mp3);
    s_nfiles = media_list(s_files, MEDIA_MAX_FILES);
    for (int i = 0; i < s_nfiles; i++) {
        lv_obj_t *b = lv_list_add_button(s_list_mp3, LV_SYMBOL_FILE, s_files[i].name);
        lv_obj_add_event_cb(b, play_file_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    if (s_nfiles == 0) lv_list_add_text(s_list_mp3, "Nessun file in /mp3");
}

static lv_obj_t *new_list(lv_obj_t *page, const char *title, int x)
{
    lv_obj_t *t = new_label(page, title, &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, x, 58);
    lv_obj_t *l = lv_list_create(page);
    lv_obj_set_size(l, 224, 150);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, 84);
    lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_OFF);
    return l;
}

static void build_radio(void)
{
    add_back(s_page_radio, "Radio");
    s_list_radio = new_list(s_page_radio, "Stazioni", 8);
    s_list_mp3 = new_list(s_page_radio, "File MP3", 248);

    lv_obj_t *stop = lv_button_create(s_page_radio);
    lv_obj_set_size(stop, 110, 48);
    lv_obj_align(stop, LV_ALIGN_BOTTOM_LEFT, 8, -8);
    lv_obj_t *sl = lv_label_create(stop);
    lv_label_set_text(sl, LV_SYMBOL_STOP " Stop");
    lv_obj_center(sl);
    lv_obj_add_event_cb(stop, stop_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_add_event_cb(s_page_radio, refresh_lists_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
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
    s_page_settings = new_page();

    build_main();
    build_radio();
    build_led();
    ui_alarm_build(s_page_alarm);
    ui_settings_build(s_page_settings);
    ui_idle_build();

    lv_screen_load(s_main);
    lvgl_port_unlock();
}
