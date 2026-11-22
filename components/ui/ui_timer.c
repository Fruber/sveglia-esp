#include <stdio.h>
#include <string.h>
#include "alarms.h"
#include "audio.h"
#include "board.h"
#include "ui_internal.h"

/* Pagina Timer divisa in due: a sinistra il cronometro, a destra il conto alla rovescia.
 * I tempi si basano su lv_tick, quindi continuano a correre anche quando la pagina non e' visibile. */

typedef enum { CD_IDLE, CD_RUN, CD_PAUSE, CD_RING } cd_state_t;

static lv_obj_t *s_page;
static lv_obj_t *s_sw_lbl, *s_sw_start_lbl;
static lv_obj_t *s_cd_lbl, *s_cd_start_lbl, *s_roll_min, *s_roll_sec, *s_colon;

/* cronometro */
static bool s_sw_run;
static uint32_t s_sw_acc, s_sw_t0;

/* conto alla rovescia */
static cd_state_t s_cd = CD_IDLE;
static uint32_t s_cd_len, s_cd_t0, s_cd_rem, s_ring_t0;
static int s_ring_div;

#define RING_TIMEOUT_MS 60000

static uint32_t sw_elapsed(void) { return s_sw_acc + (s_sw_run ? lv_tick_elaps(s_sw_t0) : 0); }

static uint32_t cd_remaining(void)
{
    if (s_cd == CD_RUN) {
        uint32_t el = lv_tick_elaps(s_cd_t0);
        return el >= s_cd_len ? 0 : s_cd_len - el;
    }
    if (s_cd == CD_RING) return 0;
    return s_cd_rem;
}

static void fmt_ms(char *buf, size_t len, uint32_t ms, bool tenths)
{
    uint32_t s = ms / 1000, t = (ms % 1000) / 100;
    if (s >= 3600) snprintf(buf, len, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    else if (tenths) snprintf(buf, len, "%02u:%02u.%u", (unsigned)(s / 60), (unsigned)(s % 60), (unsigned)t);
    else snprintf(buf, len, "%02u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static void set_if_changed(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}

/* testo per Home e inattivita': solo cio' che e' attivo (in corso o in pausa) */
bool ui_timer_summary(char *buf, size_t len)
{
    char a[16], b[16];
    bool sw = s_sw_run || s_sw_acc > 0;
    bool cd = s_cd != CD_IDLE;
    if (!sw && !cd) {
        buf[0] = 0;
        return false;
    }
    if (sw) fmt_ms(a, sizeof(a), sw_elapsed(), false);
    if (cd) fmt_ms(b, sizeof(b), (s_cd == CD_RUN || s_cd == CD_PAUSE) ? cd_remaining() + (s_cd == CD_RUN ? 999 : 0) : 0, false);
    if (sw && cd) snprintf(buf, len, "Crono %s   Timer %s", a, b);
    else if (sw) snprintf(buf, len, "Crono %s", a);
    else snprintf(buf, len, "Timer %s", b);
    return true;
}

static void refresh_buttons(void)
{
    set_if_changed(s_sw_start_lbl, s_sw_run ? "Stop" : (s_sw_acc ? "Riprendi" : "Avvia"));
    const char *t = "Avvia";
    if (s_cd == CD_RUN) t = "Pausa";
    else if (s_cd == CD_PAUSE) t = "Riprendi";
    else if (s_cd == CD_RING) t = "Stop";
    set_if_changed(s_cd_start_lbl, t);

    bool edit = s_cd == CD_IDLE;   /* in impostazione: rulli; altrimenti il tempo che scorre */
    if (edit) {
        lv_obj_remove_flag(s_roll_min, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_roll_sec, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_colon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_cd_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_roll_min, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_roll_sec, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_colon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_cd_lbl, LV_OBJ_FLAG_HIDDEN);
    }
}

static void refresh_labels(void)
{
    char b[24];
    fmt_ms(b, sizeof(b), sw_elapsed(), true);
    set_if_changed(s_sw_lbl, b);
    if (s_cd != CD_IDLE) {
        /* si arrotonda per eccesso: "00:00" compare solo quando e' davvero scaduto */
        uint32_t r = cd_remaining();
        fmt_ms(b, sizeof(b), s_cd == CD_RUN ? r + 999 : r, false);
        set_if_changed(s_cd_lbl, b);
        lv_obj_set_style_text_color(s_cd_lbl,
                                    s_cd == CD_RING ? ((s_ring_div & 1) ? lv_palette_main(LV_PALETTE_RED) : lv_color_white())
                                                    : (s_cd == CD_PAUSE ? lv_palette_main(LV_PALETTE_GREY) : lv_color_white()), 0);
    }
}

/* ---------- comandi ---------- */

static void sw_start_cb(lv_event_t *e)
{
    if (s_sw_run) {
        s_sw_acc = sw_elapsed();
        s_sw_run = false;
    } else {
        s_sw_t0 = lv_tick_get();
        s_sw_run = true;
    }
    refresh_buttons();
    refresh_labels();
}

static void sw_reset_cb(lv_event_t *e)
{
    s_sw_run = false;
    s_sw_acc = 0;
    refresh_buttons();
    refresh_labels();
}

static void cd_start_cb(lv_event_t *e)
{
    switch (s_cd) {
    case CD_IDLE: {
        uint32_t len = ((uint32_t)lv_roller_get_selected(s_roll_min) * 60 + lv_roller_get_selected(s_roll_sec)) * 1000u;
        if (len == 0) return;
        s_cd_len = len;
        s_cd_t0 = lv_tick_get();
        s_cd = CD_RUN;
        break;
    }
    case CD_RUN:
        s_cd_rem = cd_remaining();
        s_cd = CD_PAUSE;
        break;
    case CD_PAUSE:
        s_cd_len = s_cd_rem;
        s_cd_t0 = lv_tick_get();
        s_cd = CD_RUN;
        break;
    case CD_RING:
        s_cd = CD_IDLE;
        break;
    }
    refresh_buttons();
    refresh_labels();
}

static void cd_reset_cb(lv_event_t *e)
{
    s_cd = CD_IDLE;
    refresh_buttons();
}

/* ogni 100 ms: aggiorna i testi se la pagina e' visibile e controlla la scadenza */
static void tick_cb(lv_timer_t *t)
{
    if (s_cd == CD_RUN && cd_remaining() == 0) {
        s_cd = CD_RING;
        s_ring_t0 = lv_tick_get();
        s_ring_div = 0;
        lv_display_trigger_activity(board_display());   /* sveglia lo schermo e riporta fuori dall'inattivita' */
        if (alarms_state() == ALARM_IDLE) lv_screen_load(s_page);
        audio_beep();
        refresh_buttons();
    }
    if (s_cd == CD_RING) {
        if (lv_tick_elaps(s_ring_t0) >= RING_TIMEOUT_MS) {
            s_cd = CD_IDLE;
            refresh_buttons();
        } else {
            int step = (int)(lv_tick_elaps(s_ring_t0) / 500);
            if (step != s_ring_div) {
                s_ring_div = step;
                if (step % 6 == 0) audio_beep();   /* un gruppo di bip ogni 3 s */
            }
        }
    }
    if (lv_screen_active() == s_page) refresh_labels();
}

/* ---------- costruzione ---------- */

static lv_obj_t *add_button(const char *txt, int x, lv_event_cb_t cb, lv_obj_t **label_out)
{
    lv_obj_t *b = lv_button_create(s_page);
    lv_obj_set_size(b, 104, 46);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, x, 200);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    if (label_out) *label_out = l;
    return b;
}

static lv_obj_t *make_roller(const char *opts, int x)
{
    lv_obj_t *r = lv_roller_create(s_page);
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_INFINITE);
    lv_roller_set_visible_row_count(r, 3);
    lv_obj_set_width(r, 80);
    lv_obj_set_style_text_font(r, &lv_font_montserrat_28, 0);
    lv_obj_set_scrollbar_mode(r, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_GESTURE_BUBBLE);   /* trascinare il rullo non cambia pagina */
    lv_obj_align(r, LV_ALIGN_TOP_LEFT, x, 58);
    return r;
}

static void build_options(char *dst, size_t len, int count)
{
    size_t pos = 0;
    for (int i = 0; i < count && pos + 4 < len; i++) pos += snprintf(dst + pos, len - pos, i ? "\n%02d" : "%02d", i);
}

void ui_timer_build(lv_obj_t *page)
{
    s_page = page;
    lv_color_t grey = lv_palette_main(LV_PALETTE_GREY);

    /* divisione verticale al centro */
    lv_obj_t *div = lv_obj_create(page);
    lv_obj_remove_style_all(div);
    lv_obj_set_size(div, 2, 236);
    lv_obj_set_style_bg_color(div, lv_palette_darken(LV_PALETTE_GREY, 3), 0);
    lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);
    lv_obj_align(div, LV_ALIGN_TOP_LEFT, 239, 10);

    /* sinistra: cronometro */
    lv_obj_t *h1 = ui_new_label(page, "Cronometro", &lv_font_montserrat_20, grey);
    lv_obj_set_width(h1, 240);
    lv_obj_set_style_text_align(h1, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(h1, LV_ALIGN_TOP_LEFT, 0, 12);
    s_sw_lbl = ui_new_label(page, "00:00.0", &lv_font_montserrat_48, lv_color_white());
    lv_obj_set_width(s_sw_lbl, 240);
    lv_obj_set_style_text_align(s_sw_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_sw_lbl, LV_ALIGN_TOP_LEFT, 0, 84);
    add_button("Avvia", 10, sw_start_cb, &s_sw_start_lbl);
    add_button("Azzera", 126, sw_reset_cb, NULL);

    /* destra: conto alla rovescia */
    lv_obj_t *h2 = ui_new_label(page, "Conto alla rovescia", &lv_font_montserrat_20, grey);
    lv_obj_set_width(h2, 240);
    lv_obj_set_style_text_align(h2, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(h2, LV_ALIGN_TOP_LEFT, 240, 12);

    char mins[320], secs[200];
    build_options(mins, sizeof(mins), 100);
    build_options(secs, sizeof(secs), 60);
    s_roll_min = make_roller(mins, 266);
    s_colon = ui_new_label(page, ":", &lv_font_montserrat_28, lv_color_white());
    lv_obj_align(s_colon, LV_ALIGN_TOP_LEFT, 350, 96);
    s_roll_sec = make_roller(secs, 368);
    lv_roller_set_selected(s_roll_min, 5, LV_ANIM_OFF);   /* predefinito 05:00 */

    s_cd_lbl = ui_new_label(page, "00:00", &lv_font_montserrat_48, lv_color_white());
    lv_obj_set_width(s_cd_lbl, 240);
    lv_obj_set_style_text_align(s_cd_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_cd_lbl, LV_ALIGN_TOP_LEFT, 240, 84);
    lv_obj_add_flag(s_cd_lbl, LV_OBJ_FLAG_HIDDEN);
    add_button("Avvia", 250, cd_start_cb, &s_cd_start_lbl);
    add_button("Azzera", 366, cd_reset_cb, NULL);

    lv_timer_create(tick_cb, 100, NULL);
}
