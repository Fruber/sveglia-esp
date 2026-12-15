#include <stdio.h>
#include <time.h>
#include "net.h"
#include "settings.h"
#include "ui_internal.h"

/* Pagina Impostazioni: inattivita', abbassamento luminosita', fascia oraria e data/ora manuale.
 * Le righe scorrono in verticale. Le impostazioni si salvano 1,5 s dopo l'ultima modifica (o subito uscendo);
 * data e ora si applicano solo con il pulsante "Imposta data e ora". */

enum { F_IDLE, F_START, F_END, F_DAY, F_MONTH, F_YEAR, F_HOUR, F_MIN };

static int s_day = 1, s_month = 1, s_year = 2026, s_hour = 12, s_min;
static lv_obj_t *s_box, *s_val_day, *s_val_month, *s_val_year, *s_val_hour, *s_val_min, *s_time_state, *s_net;

static settings_t s_set;
static bool s_dirty;
static lv_timer_t *s_save_timer;
static lv_obj_t *s_val_idle, *s_val_start, *s_val_end, *s_sw_dim, *s_sl_level, *s_val_level;

static int wrap(int v, int lo, int hi)
{
    return v < lo ? hi : v > hi ? lo : v;
}

static void update_time_widgets(void)
{
    lv_label_set_text_fmt(s_val_day, "%d", s_day);
    lv_label_set_text_fmt(s_val_month, "%d", s_month);
    lv_label_set_text_fmt(s_val_year, "%d", s_year);
    lv_label_set_text_fmt(s_val_hour, "%02d", s_hour);
    lv_label_set_text_fmt(s_val_min, "%02d", s_min);
}

/* riparte dall'ora corrente, se valida */
static void load_time(void)
{
    if (net_time_valid()) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        s_day = tm.tm_mday;
        s_month = tm.tm_mon + 1;
        s_year = tm.tm_year + 1900;
        s_hour = tm.tm_hour;
        s_min = tm.tm_min;
    }
    lv_label_set_text(s_time_state, !net_time_valid() ? "Ora non impostata" : net_time_synced() ? "Da internet" : "Non sincronizzata");
    update_time_widgets();
}

/* riga in cima: segnale WiFi e indirizzo IP */
static void update_net(void)
{
    char ip[16], buf[64];
    int rssi;
    if (net_get_link(ip, sizeof(ip), &rssi)) {
        const char *q = rssi >= -60 ? "ottimo" : rssi >= -70 ? "buono" : rssi >= -80 ? "debole" : "scarso";
        snprintf(buf, sizeof(buf), LV_SYMBOL_WIFI " %d dBm (%s)   IP %s", rssi, q, ip);
    } else {
        snprintf(buf, sizeof(buf), LV_SYMBOL_WARNING " WiFi non connesso");
    }
    if (lv_strcmp(lv_label_get_text(s_net), buf) != 0) lv_label_set_text(s_net, buf);
}

static void net_timer_cb(lv_timer_t *t)
{
    if (lv_screen_active() == lv_obj_get_parent(s_box)) update_net();
}

static void set_time_cb(lv_event_t *e)
{
    bool ok = net_set_time(s_year, s_month, s_day, s_hour, s_min);
    lv_label_set_text(s_time_state, ok ? "Impostata" : "Data non valida");
}

static void update_widgets(void)
{
    if (s_set.idle_minutes == 0) lv_label_set_text(s_val_idle, "Mai");
    else lv_label_set_text_fmt(s_val_idle, "%d min", s_set.idle_minutes);
    lv_label_set_text_fmt(s_val_start, "%02d:%02d", s_set.dim_start_h, s_set.dim_start_m);
    lv_label_set_text_fmt(s_val_end, "%02d:%02d", s_set.dim_end_h, s_set.dim_end_m);
    if (s_set.dim_enabled) lv_obj_add_state(s_sw_dim, LV_STATE_CHECKED);
    else lv_obj_remove_state(s_sw_dim, LV_STATE_CHECKED);
    lv_slider_set_value(s_sl_level, s_set.dim_level, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_val_level, "%d%%", s_set.dim_level);
}

static void save_now(void)
{
    lv_timer_pause(s_save_timer);
    s_dirty = false;
    settings_set(&s_set);
}

static void schedule_save(void)
{
    s_dirty = true;
    lv_timer_reset(s_save_timer);
    lv_timer_resume(s_save_timer);
}

static void save_timer_cb(lv_timer_t *t)
{
    save_now();
}

/* user data = campo * 2 + (1 se "+", 0 se "-"); pressione prolungata = passo grande */
static void step_cb(lv_event_t *e)
{
    intptr_t ud = (intptr_t)lv_event_get_user_data(e);
    int field = (int)(ud >> 1);
    int dir = (ud & 1) ? 1 : -1;
    bool big = lv_event_get_code(e) == LV_EVENT_LONG_PRESSED_REPEAT;

    if (field >= F_DAY) {   /* data e ora: si applicano col pulsante */
        if (field == F_DAY) s_day = wrap(s_day + dir * (big ? 5 : 1), 1, 31);
        else if (field == F_MONTH) s_month = wrap(s_month + dir, 1, 12);
        else if (field == F_YEAR) s_year = wrap(s_year + dir, 2024, 2099);
        else if (field == F_HOUR) s_hour = wrap(s_hour + dir, 0, 23);
        else s_min = wrap(s_min + dir * (big ? 5 : 1), 0, 59);
        update_time_widgets();
        return;
    }
    if (field == F_IDLE) {
        int v = s_set.idle_minutes + dir * (big ? 5 : 1);
        s_set.idle_minutes = (uint8_t)(v < 0 ? 0 : v > 240 ? 240 : v);
    } else {
        uint8_t *h = field == F_START ? &s_set.dim_start_h : &s_set.dim_end_h;
        uint8_t *m = field == F_START ? &s_set.dim_start_m : &s_set.dim_end_m;
        int mins = (*h * 60 + *m + dir * (big ? 60 : 15)) % 1440;   /* gira intorno alla mezzanotte */
        if (mins < 0) mins += 1440;
        *h = (uint8_t)(mins / 60);
        *m = (uint8_t)(mins % 60);
    }
    update_widgets();
    schedule_save();
}

static void dim_cb(lv_event_t *e)
{
    s_set.dim_enabled = lv_obj_has_state(s_sw_dim, LV_STATE_CHECKED);
    schedule_save();
}

static void level_cb(lv_event_t *e)
{
    s_set.dim_level = (uint8_t)lv_slider_get_value(s_sl_level);
    lv_label_set_text_fmt(s_val_level, "%d%%", s_set.dim_level);
    schedule_save();
}

static void load_cb(lv_event_t *e)
{
    settings_get(&s_set);
    update_widgets();
    load_time();
    update_net();
    lv_obj_scroll_to_y(s_box, 0, LV_ANIM_OFF);
}

static void unload_cb(lv_event_t *e)
{
    if (s_dirty) save_now();
}

static int row_y(int i)
{
    return 34 + i * 40;   /* coordinate dentro il contenitore che scorre */
}

static lv_obj_t *add_name(lv_obj_t *page, int row, const char *name)
{
    lv_obj_t *l = ui_new_label(page, name, &lv_font_montserrat_20, lv_color_white());
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 16, row_y(row) + 6);
    return l;
}

static lv_obj_t *add_step_button(lv_obj_t *page, int row, int x, const char *symbol, int field, bool plus)
{
    lv_obj_t *b = lv_button_create(page);
    lv_obj_set_size(b, 70, 34);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, row_y(row));
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, symbol);
    lv_obj_center(l);
    void *ud = (void *)(intptr_t)(field * 2 + (plus ? 1 : 0));
    lv_obj_add_event_cb(b, step_cb, LV_EVENT_SHORT_CLICKED, ud);
    lv_obj_add_event_cb(b, step_cb, LV_EVENT_LONG_PRESSED_REPEAT, ud);
    return b;
}

static lv_obj_t *add_stepper(lv_obj_t *page, int row, const char *name, int field)
{
    add_name(page, row, name);
    lv_obj_t *val = ui_new_label(page, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_LIGHT_BLUE));
    lv_obj_set_width(val, 100);
    lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(val, LV_ALIGN_TOP_LEFT, 196, row_y(row) + 6);
    add_step_button(page, row, 304, LV_SYMBOL_MINUS, field, false);
    add_step_button(page, row, 390, LV_SYMBOL_PLUS, field, true);
    return val;
}

void ui_settings_build(lv_obj_t *page)
{
    ui_add_title(page, "Impostazioni");

    s_box = lv_obj_create(page);
    lv_obj_remove_style_all(s_box);
    lv_obj_set_size(s_box, 480, 216);
    lv_obj_set_pos(s_box, 0, 46);
    lv_obj_set_scroll_dir(s_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_box, LV_SCROLLBAR_MODE_ON);
    lv_obj_set_style_bg_opa(s_box, LV_OPA_50, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(s_box, lv_palette_main(LV_PALETTE_GREY), LV_PART_SCROLLBAR);
    lv_obj_set_style_width(s_box, 5, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_bottom(s_box, 6, 0);

    s_net = ui_new_label(s_box, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_LIGHT_BLUE));
    lv_obj_align(s_net, LV_ALIGN_TOP_LEFT, 16, 4);
    lv_timer_create(net_timer_cb, 3000, NULL);

    s_val_idle = add_stepper(s_box, 0, "Inattivita'", F_IDLE);

    add_name(s_box, 1, "Abbassa luminosita'");
    s_sw_dim = lv_switch_create(s_box);
    lv_obj_align(s_sw_dim, LV_ALIGN_TOP_LEFT, 402, row_y(1) + 2);
    lv_obj_add_event_cb(s_sw_dim, dim_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_val_start = add_stepper(s_box, 2, "Dalle", F_START);
    s_val_end = add_stepper(s_box, 3, "Alle", F_END);

    add_name(s_box, 4, "Livello");
    s_sl_level = lv_slider_create(s_box);
    lv_slider_set_range(s_sl_level, 1, 100);
    lv_obj_set_size(s_sl_level, 230, 14);
    lv_obj_align(s_sl_level, LV_ALIGN_TOP_LEFT, 130, row_y(4) + 12);
    lv_obj_add_event_cb(s_sl_level, level_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_remove_flag(s_sl_level, LV_OBJ_FLAG_GESTURE_BUBBLE);   /* trascinare lo slider non cambia pagina */
    s_val_level = ui_new_label(s_box, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_LIGHT_BLUE));
    lv_obj_align(s_val_level, LV_ALIGN_TOP_LEFT, 380, row_y(4) + 6);

    s_time_state = ui_new_label(s_box, "", &lv_font_montserrat_14, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_align(s_time_state, LV_ALIGN_TOP_LEFT, 196, row_y(5) + 10);
    add_name(s_box, 5, "Data e ora");
    s_val_day = add_stepper(s_box, 6, "Giorno", F_DAY);
    s_val_month = add_stepper(s_box, 7, "Mese", F_MONTH);
    s_val_year = add_stepper(s_box, 8, "Anno", F_YEAR);
    s_val_hour = add_stepper(s_box, 9, "Ora", F_HOUR);
    s_val_min = add_stepper(s_box, 10, "Minuti", F_MIN);
    lv_obj_t *set = lv_button_create(s_box);
    lv_obj_set_size(set, 444, 36);
    lv_obj_align(set, LV_ALIGN_TOP_LEFT, 16, row_y(11));
    lv_obj_t *sl = lv_label_create(set);
    lv_label_set_text(sl, "Imposta data e ora");
    lv_obj_center(sl);
    lv_obj_add_event_cb(set, set_time_cb, LV_EVENT_CLICKED, NULL);

    s_save_timer = lv_timer_create(save_timer_cb, 1500, NULL);
    lv_timer_pause(s_save_timer);

    lv_obj_add_event_cb(page, load_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(page, unload_cb, LV_EVENT_SCREEN_UNLOAD_START, NULL);

    settings_get(&s_set);
    update_widgets();
    load_time();
    update_net();
}
