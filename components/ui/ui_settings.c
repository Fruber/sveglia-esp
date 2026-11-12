#include <stdio.h>
#include "settings.h"
#include "ui_internal.h"

/* Pagina Impostazioni: inattivita', abbassamento luminosita' e fascia oraria.
 * Le modifiche si salvano 1,5 s dopo l'ultima (o subito uscendo dalla pagina). */

enum { F_IDLE, F_START, F_END };

static settings_t s_set;
static bool s_dirty;
static lv_timer_t *s_save_timer;
static lv_obj_t *s_val_idle, *s_val_start, *s_val_end, *s_sw_dim, *s_sl_level, *s_val_level;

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
}

static void unload_cb(lv_event_t *e)
{
    if (s_dirty) save_now();
}

static int row_y(int i)
{
    return 52 + i * 40;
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

    s_val_idle = add_stepper(page, 0, "Inattivita'", F_IDLE);

    add_name(page, 1, "Abbassa luminosita'");
    s_sw_dim = lv_switch_create(page);
    lv_obj_align(s_sw_dim, LV_ALIGN_TOP_LEFT, 402, row_y(1) + 2);
    lv_obj_add_event_cb(s_sw_dim, dim_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_val_start = add_stepper(page, 2, "Dalle", F_START);
    s_val_end = add_stepper(page, 3, "Alle", F_END);

    add_name(page, 4, "Livello");
    s_sl_level = lv_slider_create(page);
    lv_slider_set_range(s_sl_level, 1, 100);
    lv_obj_set_size(s_sl_level, 230, 14);
    lv_obj_align(s_sl_level, LV_ALIGN_TOP_LEFT, 130, row_y(4) + 12);
    lv_obj_add_event_cb(s_sl_level, level_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_remove_flag(s_sl_level, LV_OBJ_FLAG_GESTURE_BUBBLE);   /* trascinare lo slider non cambia pagina */
    s_val_level = ui_new_label(page, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_LIGHT_BLUE));
    lv_obj_align(s_val_level, LV_ALIGN_TOP_LEFT, 380, row_y(4) + 6);

    s_save_timer = lv_timer_create(save_timer_cb, 1500, NULL);
    lv_timer_pause(s_save_timer);

    lv_obj_add_event_cb(page, load_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(page, unload_cb, LV_EVENT_SCREEN_UNLOAD_START, NULL);

    settings_get(&s_set);
    update_widgets();
}
