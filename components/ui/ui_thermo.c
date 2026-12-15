#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "icons_env.h"
#include "net.h"
#include "panels.h"
#include "thermostat.h"
#include "ui_internal.h"

/* Pagina Termostato: selettori in alto, setpoint modificabile, temperatura attuale e 48 barre (una per mezzora).
 * Sotto-pagine: Impostazioni (livelli di temperatura, T.fissa, isteresi, correzione sonda) e Calendario. */

#define NAV_ACTIVE 5   /* indice della pagina Termostato nella barra: le sotto-pagine mostrano la sua icona verde */
#define BAR_PITCH 9
#define BAR_W 8

static lv_obj_t *s_main, *s_set_page, *s_ed_page;

/* ---------- barre ---------- */

static lv_color_t level_color(int level)
{
    switch (level) {
    case TH_FROST: return lv_palette_darken(LV_PALETTE_LIGHT_BLUE, 2);
    case TH_LOW: return lv_palette_main(LV_PALETTE_GREEN);
    case TH_HIGH: return lv_palette_main(LV_PALETTE_ORANGE);
    default: return lv_palette_darken(LV_PALETTE_GREY, 3);
    }
}

/* Le barre sono disegnate da un solo oggetto: 48 oggetti per grafico esaurivano la RAM interna */
typedef struct {
    lv_obj_t *obj;
    uint8_t level[TH_SLOTS];
    int cur;
    int x0, base, h[3], h_none;
} bars_t;

static void bars_draw_cb(lv_event_t *e)
{
    bars_t *b = lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t oa;
    lv_obj_get_coords(b->obj, &oa);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = 1;
    d.bg_opa = LV_OPA_COVER;
    for (int i = 0; i < TH_SLOTS; i++) {
        int lv = b->level[i];
        int h = lv <= TH_HIGH ? b->h[lv] : b->h_none;
        d.bg_color = i == b->cur ? lv_color_white() : level_color(lv <= TH_HIGH ? lv : 3);
        lv_area_t a = {oa.x1 + i * BAR_PITCH, oa.y2 - h + 1, oa.x1 + i * BAR_PITCH + BAR_W - 1, oa.y2};
        lv_draw_rect(layer, &d, &a);
    }
}

static void bars_create(bars_t *b, lv_obj_t *parent, int x0, int base, int h_frost, int h_low, int h_high, int h_none)
{
    b->x0 = x0;
    b->base = base;
    b->h[0] = h_frost;
    b->h[1] = h_low;
    b->h[2] = h_high;
    b->h_none = h_none;
    b->cur = -1;
    memset(b->level, 255, sizeof(b->level));
    b->obj = lv_obj_create(parent);
    lv_obj_remove_style_all(b->obj);
    lv_obj_remove_flag(b->obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(b->obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(b->obj, TH_SLOTS * BAR_PITCH, h_high);
    lv_obj_set_pos(b->obj, x0, base - h_high);
    lv_obj_add_event_cb(b->obj, bars_draw_cb, LV_EVENT_DRAW_MAIN, b);
}

/* level[i] = 0..2 oppure 255 (nessun profilo); cur = mezzora corrente da evidenziare (-1 = nessuna) */
static void bars_update(bars_t *b, const uint8_t *level, int cur)
{
    if (b->cur == cur && memcmp(b->level, level, TH_SLOTS) == 0) return;
    memcpy(b->level, level, TH_SLOTS);
    b->cur = cur;
    lv_obj_invalidate(b->obj);
}

static void hour_labels(lv_obj_t *page, int x0, int y)
{
    static const char *const txt[] = {"0", "6", "12", "18", "24"};
    for (int i = 0; i < 5; i++) {
        lv_obj_t *l = ui_new_label(page, txt[i], &lv_font_montserrat_14, lv_palette_main(LV_PALETTE_GREY));
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, x0 + i * 12 * BAR_PITCH - (i == 4 ? 14 : 0), y);
    }
}

/* ---------- selettori (lv_buttonmatrix a scelta unica) ---------- */

static void style_matrix(lv_obj_t *m)
{
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_set_style_pad_gap(m, 4, 0);
    lv_obj_set_style_bg_color(m, lv_color_black(), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_border_color(m, lv_palette_main(LV_PALETTE_BLUE), LV_PART_ITEMS);
    lv_obj_set_style_border_width(m, 2, LV_PART_ITEMS);
    lv_obj_set_style_text_color(m, lv_color_white(), LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(m, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, lv_palette_main(LV_PALETTE_BLUE), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(m, lv_color_white(), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(m, lv_palette_main(LV_PALETTE_BLUE), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_remove_flag(m, LV_OBJ_FLAG_GESTURE_BUBBLE);
}

static lv_obj_t *make_matrix(lv_obj_t *page, const char *const *map, int x, int y, int w, int h, lv_event_cb_t cb)
{
    lv_obj_t *m = lv_buttonmatrix_create(page);
    lv_buttonmatrix_set_map(m, map);
    lv_buttonmatrix_set_button_ctrl_all(m, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(m, true);
    lv_obj_set_size(m, w, h);
    lv_obj_set_pos(m, x, y);
    style_matrix(m);
    lv_obj_add_event_cb(m, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return m;
}

/* ---------- pagina principale ---------- */

static lv_obj_t *s_b1, *s_b1_off, *s_b1_cal, *s_b1_fire, *s_pri, *s_pri_sub, *s_sp, *s_now, *s_clock, *s_date, *s_flame;
static lv_obj_t *s_menu, *s_menu_btn[4];
/* pulsanti dei pannelli 1 e 2: fiamma rossa = chiede calore, grigia = a riposo, X = disattivato */
static lv_obj_t *s_pan[2], *s_pan_flame[2], *s_pan_num[2];
static bars_t s_bars;

static void fmt_t(char *buf, size_t len, int tenths)
{
    snprintf(buf, len, "%s%d.%d C", tenths < 0 ? "-" : "", abs(tenths) / 10, abs(tenths) % 10);
}

static void set_if_changed(lv_obj_t *l, const char *t)
{
    if (lv_strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}

/* aspetto del pulsante del primo selettore: spento / calendario (settimanale) / fiamma su rosso (on) */
static void b1_update(th_mode1_t m)
{
    lv_color_t bg = m == TH_M1_ON ? lv_palette_main(LV_PALETTE_RED) : lv_color_black();
    lv_color_t bd = m == TH_M1_OFF ? lv_palette_darken(LV_PALETTE_GREY, 1) : m == TH_M1_ON ? lv_palette_main(LV_PALETTE_RED) : lv_palette_main(LV_PALETTE_BLUE);
    lv_obj_set_style_bg_color(s_b1, bg, 0);
    lv_obj_set_style_border_color(s_b1, bd, 0);
    if (m == TH_M1_OFF) lv_obj_remove_flag(s_b1_off, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_b1_off, LV_OBJ_FLAG_HIDDEN);
    if (m == TH_M1_WEEKLY) lv_obj_remove_flag(s_b1_cal, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_b1_cal, LV_OBJ_FLAG_HIDDEN);
    if (m == TH_M1_ON) lv_obj_remove_flag(s_b1_fire, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_b1_fire, LV_OBJ_FLAG_HIDDEN);
}

static void update_panels(void)
{
    for (int i = 0; i < 2; i++) {
        panel_info_t p;
        panels_get(i + 1, &p);
        bool hot = p.enabled && p.online && p.demand;
        lv_obj_set_style_image_recolor(s_pan_flame[i], hot ? lv_palette_main(LV_PALETTE_RED) : lv_palette_darken(LV_PALETTE_GREY, 1), 0);
        lv_obj_set_style_image_opa(s_pan_flame[i], p.online ? LV_OPA_COVER : LV_OPA_30, 0);   /* sbiadita = non raggiungibile */
        char t[16];
        if (p.enabled) snprintf(t, sizeof(t), "%d", i + 1);
        else snprintf(t, sizeof(t), "%d" LV_SYMBOL_CLOSE, i + 1);
        set_if_changed(s_pan_num[i], t);
        lv_color_t bd = !p.enabled ? lv_palette_darken(LV_PALETTE_GREY, 3)
                        : i + 1 == panels_id() ? lv_color_white() : lv_palette_main(LV_PALETTE_BLUE);
        lv_obj_set_style_border_color(s_pan[i], bd, 0);
    }
}

static void pan_cb(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    panel_info_t p;
    panels_get(id, &p);
    panels_set_enabled(id, !p.enabled);
    update_panels();
}

static void refresh_main(void)
{
    update_panels();
    th_status_t st;
    thermostat_get_status(&st);
    b1_update(st.m1);
    char b[40];
    /* priorita' attiva: P1, P2 oppure la temperatura fissa con il tempo che resta sotto */
    const char *sub = "";
    char subbuf[24] = "";
    if (st.m2 == TH_M2_P1) {
        snprintf(b, sizeof(b), "P1");
    } else if (st.m2 == TH_M2_P2) {
        snprintf(b, sizeof(b), "P2");
    } else if (st.m2 == TH_M2_FIXED) {
        snprintf(b, sizeof(b), "\u00b0C");
        if (st.fixed_left_s == 0xFFFFFFFFu) snprintf(subbuf, sizeof(subbuf), "senza fine");
        else {
            unsigned m = (st.fixed_left_s + 59) / 60;
            if (m >= 60) snprintf(subbuf, sizeof(subbuf), "%uh %02um", m / 60, m % 60);
            else snprintf(subbuf, sizeof(subbuf), "%u min", m);
        }
        sub = subbuf;
    } else {
        b[0] = 0;
    }
    set_if_changed(s_pri, b);
    set_if_changed(s_pri_sub, sub);
    fmt_t(b, sizeof(b), st.setpoint);
    set_if_changed(s_sp, b);
    lv_obj_set_style_text_color(s_sp, st.enabled ? lv_color_white() : lv_palette_darken(LV_PALETTE_GREY, 2), 0);
    if (st.temp_ok) {
        char t[24];
        fmt_t(t, sizeof(t), st.temp);
        snprintf(b, sizeof(b), "Attuale %s", t);
    } else {
        snprintf(b, sizeof(b), "Sonda non disponibile");
    }
    set_if_changed(s_now, b);
    ui_thermo_flame_update(s_flame);

    static const char *const DAYS[] = {"Dom", "Lun", "Mar", "Mer", "Gio", "Ven", "Sab"};
    static const char *const MONTHS[] = {"Gen", "Feb", "Mar", "Apr", "Mag", "Giu", "Lug", "Ago", "Set", "Ott", "Nov", "Dic"};
    if (net_time_valid()) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        snprintf(b, sizeof(b), "%02d:%02d", tm.tm_hour, tm.tm_min);
        set_if_changed(s_clock, b);
        snprintf(b, sizeof(b), "%s %d %s %d", DAYS[tm.tm_wday], tm.tm_mday, MONTHS[tm.tm_mon], tm.tm_year + 1900);
        set_if_changed(s_date, b);
    } else {
        set_if_changed(s_clock, "--:--");
        set_if_changed(s_date, "");
    }
    uint8_t prof[TH_SLOTS];
    thermostat_active_profile(prof);
    bars_update(&s_bars, prof, st.slot);
}

/* click: alterna Off e Settimanale; pressione lunga: On */
static void b1_click_cb(lv_event_t *e)
{
    th_status_t st;
    thermostat_get_status(&st);
    thermostat_set_mode1(st.m1 == TH_M1_OFF ? TH_M1_WEEKLY : TH_M1_OFF);
    refresh_main();
}

static void b1_long_cb(lv_event_t *e)
{
    thermostat_set_mode1(TH_M1_ON);
    refresh_main();
}

/* menu del secondo selettore, aperto toccando le barre */
static void menu_open_cb(lv_event_t *e)
{
    th_status_t st;
    thermostat_get_status(&st);
    for (int i = 0; i < 4; i++) {
        if (i == (int)st.m2) lv_obj_add_state(s_menu_btn[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_menu_btn[i], LV_STATE_CHECKED);
    }
    lv_obj_remove_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_menu);
}

static void menu_pick_cb(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
    if (v >= 0) thermostat_set_mode2((th_mode2_t)v);
    refresh_main();
}

static void sp_step_cb(lv_event_t *e)
{
    int dir = (int)(intptr_t)lv_event_get_user_data(e);
    th_status_t st;
    thermostat_get_status(&st);
    thermostat_set_setpoint((int16_t)(st.setpoint + dir * 5));
    refresh_main();
}

static void gear_cb(lv_event_t *e) { lv_screen_load(s_ed_page); }

static void tick_cb(lv_timer_t *t)
{
    if (lv_screen_active() == s_main) refresh_main();
}

static void load_main_cb(lv_event_t *e)
{
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
    refresh_main();
}

static lv_obj_t *make_btn(lv_obj_t *page, const char *txt, int x, int y, int w, int h)
{
    lv_obj_t *b = lv_button_create(page);
    lv_obj_set_size(b, w, h);
    lv_obj_set_pos(b, x, y);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *icon_on_button(lv_obj_t *btn, const lv_image_dsc_t *src)
{
    lv_obj_t *img = lv_image_create(btn);
    lv_image_set_src(img, src);
    lv_obj_set_style_image_recolor(img, lv_color_white(), 0);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_center(img);
    return img;
}

static void build_menu(lv_obj_t *page)
{
    /* indice = valore di th_mode2_t; posizione a quadrato: sinistra Disattiva / Manuale, destra P1 / P2 */
    static const char *const names[] = {"Disattiva", "P1", "P2", "Manuale"};
    static const int col[] = {0, 1, 1, 0}, row[] = {0, 0, 1, 1};
    s_menu = lv_obj_create(page);
    lv_obj_set_size(s_menu, 300, 214);
    lv_obj_align(s_menu, LV_ALIGN_TOP_MID, 0, 12);
    lv_obj_set_style_bg_color(s_menu, lv_color_make(20, 20, 20), 0);
    lv_obj_set_style_bg_opa(s_menu, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_menu, lv_palette_main(LV_PALETTE_BLUE), 0);
    lv_obj_set_style_border_width(s_menu, 2, 0);
    lv_obj_set_style_radius(s_menu, 12, 0);
    lv_obj_set_style_pad_all(s_menu, 8, 0);
    lv_obj_remove_flag(s_menu, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_menu, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_t *t = ui_new_label(s_menu, "Programmi temporanei", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_LIGHT_BLUE));
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 0);
    for (int i = 0; i < 4; i++) {
        lv_obj_t *b = lv_button_create(s_menu);
        lv_obj_set_size(b, 132, 56);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, col[i] * 140, 32 + row[i] * 62);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CHECKABLE);
        lv_obj_set_style_bg_color(b, lv_color_black(), 0);
        lv_obj_set_style_border_color(b, lv_palette_main(LV_PALETTE_BLUE), 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_bg_color(b, lv_palette_main(LV_PALETTE_BLUE), LV_STATE_CHECKED);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, names[i]);
        lv_obj_center(l);
        lv_obj_add_event_cb(b, menu_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_menu_btn[i] = b;
    }
    lv_obj_t *c = make_btn(s_menu, "Chiudi", 0, 0, 272, 30);
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, 0, 32 + 2 * 62);
    lv_obj_set_style_bg_color(c, lv_palette_darken(LV_PALETTE_GREY, 3), 0);
    lv_obj_add_event_cb(c, menu_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
}

static void build_main(lv_obj_t *page)
{
    /* primo selettore: un pulsante (click = Off/Settimanale, pressione lunga = On) */
    s_b1 = lv_button_create(page);
    lv_obj_set_size(s_b1, 64, 46);
    lv_obj_set_pos(s_b1, 8, 6);
    lv_obj_set_style_bg_opa(s_b1, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_b1, 2, 0);
    lv_obj_set_style_shadow_width(s_b1, 0, 0);
    s_b1_off = lv_label_create(s_b1);
    lv_label_set_text(s_b1_off, LV_SYMBOL_POWER);
    lv_obj_set_style_text_font(s_b1_off, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_b1_off, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_obj_center(s_b1_off);
    s_b1_cal = icon_on_button(s_b1, &icon_cal_28);
    s_b1_fire = icon_on_button(s_b1, &icon_heat_28);
    lv_obj_add_event_cb(s_b1, b1_click_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(s_b1, b1_long_cb, LV_EVENT_LONG_PRESSED, NULL);

    /* ora e data al centro */
    s_clock = ui_new_label(page, "--:--", &lv_font_montserrat_28, lv_color_white());
    lv_obj_align(s_clock, LV_ALIGN_TOP_MID, 0, 2);
    s_date = ui_new_label(page, "", &lv_font_montserrat_14, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_set_width(s_date, 200);
    lv_obj_set_style_text_align(s_date, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_date, LV_ALIGN_TOP_MID, 0, 34);

    /* fiamma di stato a sinistra dell'ingranaggio */
    s_flame = ui_thermo_flame_create(page, LV_ALIGN_TOP_RIGHT, -82, 15);
    lv_obj_t *gear = make_btn(page, LV_SYMBOL_SETTINGS, 408, 6, 64, 46);
    lv_obj_add_event_cb(gear, gear_cb, LV_EVENT_CLICKED, NULL);

    /* a destra del primo selettore: P1 / P2 / temperatura fissa (carattere dell'ora) e sotto il tempo (carattere della data) */
    s_pri = ui_new_label(page, "", &lv_font_montserrat_28, lv_palette_main(LV_PALETTE_LIGHT_BLUE));
    lv_obj_set_width(s_pri, 110);
    lv_obj_align(s_pri, LV_ALIGN_TOP_LEFT, 80, 2);
    s_pri_sub = ui_new_label(page, "", &lv_font_montserrat_14, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_set_width(s_pri_sub, 110);
    lv_obj_align(s_pri_sub, LV_ALIGN_TOP_LEFT, 80, 34);

    lv_obj_t *dn = make_btn(page, LV_SYMBOL_MINUS, 52, 92, 76, 54);
    lv_obj_add_event_cb(dn, sp_step_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)-1);
    lv_obj_add_event_cb(dn, sp_step_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void *)(intptr_t)-1);
    lv_obj_t *up = make_btn(page, LV_SYMBOL_PLUS, 316, 92, 76, 54);
    lv_obj_add_event_cb(up, sp_step_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)1);
    lv_obj_add_event_cb(up, sp_step_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void *)(intptr_t)1);
    s_sp = ui_new_label(page, "--", &lv_font_montserrat_48, lv_color_white());
    lv_obj_set_width(s_sp, 170);
    lv_obj_set_style_text_align(s_sp, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_sp, LV_ALIGN_TOP_LEFT, 137, 95);
    s_now = ui_new_label(page, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_GREY));
    lv_obj_set_width(s_now, 300);
    lv_obj_set_style_text_align(s_now, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_now, LV_ALIGN_TOP_MID, -18, 152);

    bars_create(&s_bars, page, 24, 244, 14, 30, 58, 6);
    lv_obj_add_flag(s_bars.obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_bars.obj, menu_open_cb, LV_EVENT_CLICKED, NULL);
    hour_labels(page, 24, 247);

    for (int i = 0; i < 2; i++) {
        lv_obj_t *b = lv_button_create(page);
        lv_obj_set_size(b, 64, 46);
        lv_obj_set_pos(b, 408, 58 + i * 52);
        lv_obj_set_style_bg_color(b, lv_color_black(), 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_pad_all(b, 0, 0);
        s_pan[i] = b;
        s_pan_flame[i] = icon_on_button(b, &icon_heat_28);
        lv_obj_align(s_pan_flame[i], LV_ALIGN_LEFT_MID, 4, 0);
        s_pan_num[i] = lv_label_create(b);
        lv_obj_set_style_text_font(s_pan_num[i], &lv_font_montserrat_20, 0);
        lv_label_set_text(s_pan_num[i], "");
        lv_obj_align(s_pan_num[i], LV_ALIGN_RIGHT_MID, -5, 0);
        lv_obj_add_event_cb(b, pan_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)(i + 1));
    }

    build_menu(page);

    lv_obj_add_event_cb(page, load_main_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_timer_create(tick_cb, 1000, NULL);
}

/* ---------- impostazioni ---------- */

enum { F_HIGH, F_LOW, F_FROST, F_FSP, F_FMIN, F_HYST, F_CYCLE, F_OFF, F_ID, NFIELDS };

static th_config_t s_cfg;
static lv_obj_t *s_val[NFIELDS];
static lv_timer_t *s_save_timer;
static bool s_cfg_dirty;

static void cfg_text(int f, char *buf, size_t len)
{
    switch (f) {
    case F_HIGH: fmt_t(buf, len, s_cfg.t_high); break;
    case F_LOW: fmt_t(buf, len, s_cfg.t_low); break;
    case F_FROST: fmt_t(buf, len, s_cfg.t_frost); break;
    case F_FSP: fmt_t(buf, len, s_cfg.fixed_sp); break;
    case F_FMIN:
        if (s_cfg.fixed_minutes == 0) snprintf(buf, len, "Mai");
        else snprintf(buf, len, "%u min", (unsigned)s_cfg.fixed_minutes);
        break;
    case F_HYST: snprintf(buf, len, "%d.%d C", s_cfg.hyst / 10, s_cfg.hyst % 10); break;
    case F_CYCLE: snprintf(buf, len, "%u min", (unsigned)s_cfg.min_cycle); break;
    case F_ID: snprintf(buf, len, "%d", panels_id()); break;
    default: snprintf(buf, len, "%s%d.%d C", s_cfg.offset < 0 ? "-" : "+", abs(s_cfg.offset) / 10, abs(s_cfg.offset) % 10); break;
    }
}

static void update_cfg_widgets(void)
{
    char b[24];
    for (int f = 0; f < NFIELDS; f++) {
        cfg_text(f, b, sizeof(b));
        lv_label_set_text(s_val[f], b);
    }
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void cfg_save_now(void)
{
    lv_timer_pause(s_save_timer);
    s_cfg_dirty = false;
    thermostat_set_config(&s_cfg);
}

static void cfg_save_timer_cb(lv_timer_t *t) { cfg_save_now(); }

static void cfg_step_cb(lv_event_t *e)
{
    intptr_t ud = (intptr_t)lv_event_get_user_data(e);
    int f = (int)(ud >> 1), dir = (ud & 1) ? 1 : -1;
    bool big = lv_event_get_code(e) == LV_EVENT_LONG_PRESSED_REPEAT;
    if (f == F_ID) {   /* non fa parte della configurazione del termostato: si applica subito */
        panels_set_id(clampi(panels_id() + dir, 1, PANELS_MAX));
        update_cfg_widgets();
        return;
    }
    switch (f) {
    case F_HIGH: s_cfg.t_high = (int16_t)clampi(s_cfg.t_high + dir * 5, 50, 300); break;
    case F_LOW: s_cfg.t_low = (int16_t)clampi(s_cfg.t_low + dir * 5, 50, 300); break;
    case F_FROST: s_cfg.t_frost = (int16_t)clampi(s_cfg.t_frost + dir * 5, 20, 150); break;
    case F_FSP: s_cfg.fixed_sp = (int16_t)clampi(s_cfg.fixed_sp + dir * 5, 50, 300); break;
    case F_FMIN: s_cfg.fixed_minutes = (uint16_t)clampi(s_cfg.fixed_minutes + dir * (big ? 120 : 30), 0, 4320); break;
    case F_HYST: s_cfg.hyst = (uint8_t)clampi(s_cfg.hyst + dir, 1, 20); break;
    case F_CYCLE: s_cfg.min_cycle = (uint8_t)clampi(s_cfg.min_cycle + dir * (big ? 5 : 1), 0, 30); break;
    default: s_cfg.offset = (int8_t)clampi(s_cfg.offset + dir, -50, 50); break;
    }
    update_cfg_widgets();
    s_cfg_dirty = true;
    lv_timer_reset(s_save_timer);
    lv_timer_resume(s_save_timer);
}

static void cfg_load_cb(lv_event_t *e)
{
    thermostat_get_config(&s_cfg);
    update_cfg_widgets();
}

static void cfg_unload_cb(lv_event_t *e)
{
    if (s_cfg_dirty) cfg_save_now();
}

static void back_cb(lv_event_t *e) { lv_screen_load(s_ed_page); }

static void build_settings(lv_obj_t *page)
{
    static const char *const NAMES[NFIELDS] = {"Alta", "Bassa", "Antigelo", "T. fissa", "Durata T.fissa", "Isteresi",
                                               "Tempo minimo", "Corr. sonda", "ID pannello"};
    ui_add_title(page, "Impostazioni");
    lv_obj_t *back = make_btn(page, LV_SYMBOL_LEFT, 8, 6, 60, 34);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);

    /* le righe stanno in un contenitore che scorre in verticale (barra di scorrimento visibile) */
    lv_obj_t *box = lv_obj_create(page);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 480, 216);
    lv_obj_set_pos(box, 0, 46);
    lv_obj_set_scroll_dir(box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_bg_opa(box, LV_OPA_50, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(box, lv_palette_main(LV_PALETTE_GREY), LV_PART_SCROLLBAR);
    lv_obj_set_style_width(box, 5, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(box, 4, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_GESTURE_BUBBLE);
    for (int f = 0; f < NFIELDS; f++) {
        int y = f * 36;
        lv_obj_t *n = ui_new_label(box, NAMES[f], &lv_font_montserrat_20, lv_color_white());
        lv_obj_align(n, LV_ALIGN_TOP_LEFT, 16, y + 4);
        s_val[f] = ui_new_label(box, "", &lv_font_montserrat_20, lv_palette_main(LV_PALETTE_LIGHT_BLUE));
        lv_obj_set_width(s_val[f], 110);
        lv_obj_set_style_text_align(s_val[f], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(s_val[f], LV_ALIGN_TOP_LEFT, 200, y + 4);
        for (int k = 0; k < 2; k++) {
            lv_obj_t *b = make_btn(box, k ? LV_SYMBOL_PLUS : LV_SYMBOL_MINUS, k ? 390 : 316, y, 70, 32);
            void *ud = (void *)(intptr_t)(f * 2 + k);
            lv_obj_add_event_cb(b, cfg_step_cb, LV_EVENT_SHORT_CLICKED, ud);
            lv_obj_add_event_cb(b, cfg_step_cb, LV_EVENT_LONG_PRESSED_REPEAT, ud);
        }
    }
    s_save_timer = lv_timer_create(cfg_save_timer_cb, 1500, NULL);
    lv_timer_pause(s_save_timer);
    lv_obj_add_event_cb(page, cfg_load_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(page, cfg_unload_cb, LV_EVENT_SCREEN_UNLOAD_START, NULL);
}

/* ---------- calendario ---------- */

static lv_obj_t *s_day_m, *s_brush_m, *s_ed_area;
static bars_t s_ed_bars;
static uint8_t s_prof[TH_SLOTS];
static int s_prog;          /* 0..6 giorni, 7 = P1, 8 = P2 */
static int s_brush = TH_HIGH;
static bool s_ed_dirty;

static void ed_draw(void)
{
    bars_update(&s_ed_bars, s_prof, -1);
}

static void ed_load_prog(int prog)
{
    s_prog = prog;
    thermostat_get_profile(prog, s_prof);
    ed_draw();
}

static void ed_save(void)
{
    if (!s_ed_dirty) return;
    s_ed_dirty = false;
    thermostat_set_profile(s_prog, s_prof);
}

static void day_cb(lv_event_t *e)
{
    ed_save();
    ed_load_prog((int)lv_buttonmatrix_get_selected_button(lv_event_get_target_obj(e)));
}

static void brush_cb(lv_event_t *e)
{
    s_brush = (int)lv_buttonmatrix_get_selected_button(lv_event_get_target_obj(e));
}

static void paint_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        ed_save();
        return;
    }
    lv_indev_t *in = lv_indev_active();
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    int i = (p.x - s_ed_bars.x0) / BAR_PITCH;
    if (p.x < s_ed_bars.x0) i = 0;
    i = clampi(i, 0, TH_SLOTS - 1);
    if (s_prof[i] != s_brush) {
        s_prof[i] = (uint8_t)s_brush;
        s_ed_dirty = true;
        ed_draw();
    }
}

/* copia il giorno corrente su Lun-Ven (n = 5) o su tutti i giorni (n = 7) */
static void copy_cb(lv_event_t *e)
{
    int n = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_prog > 6) return;
    ed_save();
    for (int d = 0; d < n; d++) {
        if (d != s_prog) thermostat_set_profile(d, s_prof);
    }
}

static void ed_load_cb(lv_event_t *e)
{
    ed_load_prog(s_prog);
}

static void ed_unload_cb(lv_event_t *e)
{
    ed_save();
}

static void to_settings_cb(lv_event_t *e) { lv_screen_load(s_set_page); }

static void build_editor(lv_obj_t *page)
{
    static const char *const days[] = {"Lu", "Ma", "Me", "Gi", "Ve", "Sa", "Do", "P1", "P2", ""};
    static const char *const brushes[] = {"Antigelo", "Bassa", "Alta", ""};
    ui_add_title(page, "Calendario");
    lv_obj_t *to_set = make_btn(page, "Impostazioni", 330, 6, 142, 34);
    lv_obj_add_event_cb(to_set, to_settings_cb, LV_EVENT_CLICKED, NULL);
    s_day_m = make_matrix(page, days, 8, 44, 464, 34, day_cb);
    lv_buttonmatrix_set_button_ctrl(s_day_m, 0, LV_BUTTONMATRIX_CTRL_CHECKED);

    bars_create(&s_ed_bars, page, 24, 206, 30, 62, 112, 4);
    hour_labels(page, 24, 209);

    /* area di tocco trasparente sopra le barre: si dipinge trascinando */
    s_ed_area = lv_obj_create(page);
    lv_obj_remove_style_all(s_ed_area);
    lv_obj_set_size(s_ed_area, 448, 124);
    lv_obj_set_pos(s_ed_area, 16, 84);
    lv_obj_add_flag(s_ed_area, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_ed_area, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_ed_area, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_ed_area, paint_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_ed_area, paint_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_ed_area, paint_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_ed_area, paint_cb, LV_EVENT_PRESS_LOST, NULL);

    s_brush_m = make_matrix(page, brushes, 8, 230, 270, 30, brush_cb);
    lv_buttonmatrix_set_button_ctrl(s_brush_m, 2, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_t *c5 = make_btn(page, "=Lu-Ve", 286, 230, 90, 30);
    lv_obj_add_event_cb(c5, copy_cb, LV_EVENT_CLICKED, (void *)(intptr_t)5);
    lv_obj_t *c7 = make_btn(page, "=Tutti", 382, 230, 90, 30);
    lv_obj_add_event_cb(c7, copy_cb, LV_EVENT_CLICKED, (void *)(intptr_t)7);

    lv_obj_add_event_cb(page, ed_load_cb, LV_EVENT_SCREEN_LOAD_START, NULL);
    lv_obj_add_event_cb(page, ed_unload_cb, LV_EVENT_SCREEN_UNLOAD_START, NULL);
}

/* ---------- fiamma di stato (Home e inattivita') ---------- */

lv_obj_t *ui_thermo_flame_create(lv_obj_t *page, lv_align_t align, int x, int y)
{
    lv_obj_t *img = lv_image_create(page);
    lv_image_set_src(img, &icon_heat_28);
    lv_obj_set_style_image_recolor_opa(img, LV_OPA_COVER, 0);
    lv_obj_set_style_image_recolor(img, lv_palette_darken(LV_PALETTE_GREY, 1), 0);
    lv_obj_align(img, align, x, y);
    lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
    return img;
}

void ui_thermo_flame_update(lv_obj_t *flame)
{
    th_status_t st;
    thermostat_get_status(&st);
    if (st.m1 == TH_M1_OFF && !st.heating) {
        if (!lv_obj_has_flag(flame, LV_OBJ_FLAG_HIDDEN)) lv_obj_add_flag(flame, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(flame, LV_OBJ_FLAG_HIDDEN);
    lv_color_t c = st.heating ? lv_palette_main(LV_PALETTE_RED) : lv_palette_darken(LV_PALETTE_GREY, 1);
    if (lv_color_to_u32(lv_obj_get_style_image_recolor(flame, 0)) != lv_color_to_u32(c)) lv_obj_set_style_image_recolor(flame, c, 0);
}

/* ---------- ingresso ---------- */

bool ui_thermo_is_active(void)
{
    lv_obj_t *s = lv_screen_active();
    return s == s_main || s == s_set_page || s == s_ed_page;
}

void ui_thermo_build(lv_obj_t *page)
{
    s_main = page;
    build_main(page);
    s_set_page = ui_new_page();
    build_settings(s_set_page);
    ui_nav_add(s_set_page, NAV_ACTIVE);
    s_ed_page = ui_new_page();
    build_editor(s_ed_page);
    ui_nav_add(s_ed_page, NAV_ACTIVE);
}
