#include "turns_screen.h"
#include "counter_screen.h"
#include "triggers_screen.h"
#include "../ui/dial_ui.h"
#include "../ui/theme.h"
#include "../ui/nav_home.h"
#include "../app_state.h"
#include "../turns.h"
#include "../haptic.h"
#include "../input_driver.h"
#include "../life_history.h"
#include "../net/dial_link.h"
#include <stdio.h>

typedef enum {
    R_GO = 0,     /* START / PASS TURN */
    R_UNDO,
    R_TRIGGERS,
    R_TABLE,      /* seats at the table (one-player dial only) */
    R_FIRST,      /* who goes first (before turns start) */
    R_OUT,        /* an opponent knocked out by hand */
    R_STOP,       /* hold to stop tracking turns */
} row_kind_t;

typedef struct {
    row_kind_t kind;
    uint8_t seat;
    lv_obj_t *row;
    lv_obj_t *value;
} trow_t;

#define MAX_TROWS 10
#define FOOT_RESULT_MS 3500

static lv_obj_t *s_screen = nullptr;
static lv_obj_t *s_title = nullptr;
static lv_obj_t *s_list = nullptr;
static lv_obj_t *s_foot = nullptr;
static lv_timer_t *s_foot_timer = nullptr;
static trow_t s_rows[MAX_TROWS];
static uint8_t s_count = 0;
static uint8_t s_selected = 0;
static bool s_foot_busy = false;        /* a result is showing; don't overwrite it */
static bool s_rebuild_pending = false;

static void build_rows();

/* Rows are rebuilt from lv_async_call, never inside a row's own event
 * (that would delete the object LVGL is still handling). */
static void rebuild_async_cb(void *arg) {
    (void)arg;
    s_rebuild_pending = false;
    if (s_screen) build_rows();
}

static void schedule_rebuild() {
    if (s_rebuild_pending) return;
    s_rebuild_pending = true;
    lv_async_call(rebuild_async_cb, nullptr);
}

static bool one_player_dial() { return g_game.player_count < 2; }

static void seat_name(uint8_t seat, char *buf, size_t len) { turns_seat_name(g_game, seat, buf, len); }

/* ---- footer: whose turn, or the result of the last action -------------- */

static void foot_default() {
    if (!s_foot) return;
    char buf[48], who[8];
    if (!turns_started()) {
        snprintf(buf, sizeof(buf), "NOT STARTED");
    } else if (one_player_dial() && g_turns.active == 0) {
        snprintf(buf, sizeof(buf), "YOUR TURN");
    } else {
        seat_name(g_turns.active, who, sizeof(who));
        snprintf(buf, sizeof(buf), "%s'S TURN", who);
    }
    lv_label_set_text(s_foot, buf);
    lv_obj_set_style_text_color(s_foot, theme_healthy(), 0);
}

static void foot_timer_cb(lv_timer_t *t) {
    lv_timer_pause(t);
    s_foot_busy = false;
    foot_default();
}

static void foot_result(const char *text, lv_color_t color) {
    if (!s_foot) return;
    lv_label_set_text(s_foot, text);
    lv_obj_set_style_text_color(s_foot, color, 0);
    s_foot_busy = true;
    if (!s_foot_timer) s_foot_timer = lv_timer_create(foot_timer_cb, FOOT_RESULT_MS, nullptr);
    lv_timer_reset(s_foot_timer);
    lv_timer_resume(s_foot_timer);
}

/* ---- values ---------------------------------------------------------------- */

static void row_value_text(const trow_t &r, char *buf, size_t len) {
    buf[0] = '\0';
    switch (r.kind) {
        case R_TABLE:    snprintf(buf, len, "%u", (unsigned)turns_seat_count(g_game)); break;
        case R_FIRST:    seat_name(g_turns.first, buf, len); break;
        case R_OUT:      snprintf(buf, len, "%s", g_turns.seat_out[r.seat] ? "OUT" : "IN"); break;
        case R_TRIGGERS: snprintf(buf, len, "%u", (unsigned)turns_trigger_count()); break;
        default: break;
    }
}

static void refresh() {
    if (!s_screen) return;
    char buf[24];
    if (s_title) {
        if (turns_started()) snprintf(buf, sizeof(buf), "TURN %u", (unsigned)g_turns.number);
        else snprintf(buf, sizeof(buf), "TURNS");
        lv_label_set_text(s_title, buf);
    }
    for (uint8_t i = 0; i < s_count; i++) {
        trow_t &r = s_rows[i];
        if (r.value) {
            row_value_text(r, buf, sizeof(buf));
            lv_label_set_text(r.value, buf);
        }
        bool dim = (r.kind == R_UNDO && !tc_can_undo());
        dial_row_style(r.row, i == s_selected, dim);
    }
}

static void select_row(uint8_t idx) {
    if (idx >= s_count) return;
    s_selected = idx;
    refresh();
    lv_obj_scroll_to_view(s_rows[idx].row, LV_ANIM_ON);
}

/* Moves a value row one step (dir = +1/-1). */
static void step_value(const trow_t &r, int dir) {
    uint8_t n = turns_seat_count(g_game);
    switch (r.kind) {
        case R_TABLE: {
            int v = (int)n + dir;
            if (v < (int)tc_min_table_size()) v = tc_min_table_size();
            if (v > TURN_MAX_SEATS) v = TURN_MAX_SEATS;
            if (v != n) {
                tc_set_table_size((uint8_t)v);
                schedule_rebuild();   /* the OUT rows follow the table size */
                return;
            }
            break;
        }
        case R_FIRST:
            tc_set_first((uint8_t)((g_turns.first + n + dir) % n));
            break;
        case R_OUT:
            tc_set_seat_out(r.seat, !g_turns.seat_out[r.seat]);
            break;
        default:
            return;
    }
    refresh();
}

/* ---- actions --------------------------------------------------------------- */

/* Life history and feedback after anything that moved the turn. */
static void after_turn_change(int16_t life_before, const turn_report_t &r, bool was_undo) {
    if (one_player_dial()) {
        int16_t diff = g_game.players[0].life - life_before;
        if (diff != 0) life_history_push(diff, g_game.players[0].life);
    }
    char msg[64];
    turns_describe_report(g_game, r, msg, sizeof(msg));
    if (was_undo) {
        haptic_play(HAPTIC_CLICK);
        foot_result(msg[0] ? msg : "UNDONE", THEME_LIFE_TEXT);
    } else {
        if (r.fired) haptic_play2(HAPTIC_DOUBLE_CLICK, HAPTIC_BUZZ);
        else haptic_play(HAPTIC_DOUBLE_CLICK);
        if (msg[0]) foot_result(msg, r.untracked_mask ? THEME_LIFE_HURT : THEME_LIFE_TEXT);
        else foot_default();
    }
}

/* Linked dials: the host does it, and the result arrives through
 * turns_screen_link_update(). */
static void sent_to_host() {
    haptic_play(HAPTIC_CLICK);
    foot_result("SENT", THEME_LIFE_TEXT);
}

static void do_go() {
    int16_t before = g_game.players[0].life;
    turn_report_t r;
    bool was_started = turns_started();
    if (!tc_go(&r)) { sent_to_host(); return; }
    if (!was_started) schedule_rebuild();   /* START becomes PASS TURN, FIRST goes away */
    else refresh();
    after_turn_change(before, r, false);
}

static void do_undo() {
    int16_t before = g_game.players[0].life;
    turn_report_t r;
    bool was_started = turns_started();
    if (!tc_undo(&r)) {
        if (dial_link_active() && !dial_link_is_host() && tc_can_undo()) sent_to_host();
        return;
    }
    if (was_started != turns_started()) schedule_rebuild();
    else refresh();
    after_turn_change(before, r, true);
}

static void go_back() {
    counter_screen_create_anim(LV_SCR_LOAD_ANIM_FADE_ON);
    turns_screen_release();
}

static void open_triggers() {
    triggers_screen_create();
    turns_screen_release();
}

/* ---- events ---------------------------------------------------------------- */

static void row_click_cb(lv_event_t *e) {
    if (!s_screen || dial_was_swipe()) return;
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_count) return;
    trow_t r = s_rows[idx];
    switch (r.kind) {
        case R_GO:       select_row(idx); do_go(); return;
        case R_UNDO:     select_row(idx); do_undo(); return;
        case R_TRIGGERS: open_triggers(); return;
        case R_STOP:     select_row(idx); foot_result("HOLD TO STOP", THEME_LIFE_TEXT); return;
        default: break;
    }
    /* Value rows: first tap selects, a tap on the selected row steps it. */
    if (idx != s_selected) select_row(idx);
    else step_value(r, +1);
}

static void row_hold_cb(lv_event_t *e) {
    if (!s_screen) return;
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_count || s_rows[idx].kind != R_STOP) return;
    tc_stop();
    schedule_rebuild();
    haptic_play(HAPTIC_CLICK);
    foot_result("STOPPED - UNDO TO RESUME", THEME_LIFE_TEXT);
}

static void screen_gesture_cb(lv_event_t *e) {
    (void)e;
    if (!s_screen) return;
    if (dial_was_swipe()) go_back();
}

static void encoder_handler(input_encoder_event_t evt, int16_t data) {
    if (g_game.current_screen != SCREEN_TURNS || !s_screen) return;
    if (evt != INPUT_ENC_TURN || s_count == 0 || data == 0) return;
    trow_t r = s_rows[s_selected];
    if (r.kind == R_TABLE || r.kind == R_FIRST || r.kind == R_OUT) {
        step_value(r, data > 0 ? +1 : -1);
    } else {
        /* On an action row the knob moves the selection instead. */
        int next = (int)s_selected + (data > 0 ? 1 : -1);
        if (next >= 0 && next < s_count) select_row((uint8_t)next);
    }
}

/* ---- layout ---------------------------------------------------------------- */

static void add_row(row_kind_t kind, uint8_t seat, const char *name, bool has_value, lv_color_t accent) {
    if (s_count >= MAX_TROWS) return;
    uint8_t idx = s_count++;
    trow_t &r = s_rows[idx];
    r.kind = kind;
    r.seat = seat;
    r.row = dial_row_create(s_list, DIAL_ROW_H, accent, row_click_cb, row_hold_cb, idx);
    if (has_value) {
        dial_row_label(r.row, name, &font_bold_24, accent, LV_ALIGN_LEFT_MID, 20, 0);
        r.value = dial_row_label(r.row, "", &font_bold_24, THEME_LIFE_TEXT, LV_ALIGN_RIGHT_MID, -20, 0);
    } else {
        dial_row_label(r.row, name, &font_bold_24, accent, LV_ALIGN_CENTER, 0, 0);
        r.value = nullptr;
    }
}

static void build_rows() {
    if (!s_list) return;
    row_kind_t keep = s_count ? s_rows[s_selected].kind : R_GO;
    lv_obj_clean(s_list);
    s_count = 0;

    const lv_color_t accent = theme_accent();
    const lv_color_t go_color = THEME_GAIN;
    const bool started = turns_started();

    add_row(R_GO, 0, started ? "PASS TURN" : "START", false, go_color);
    if (!started) add_row(R_FIRST, 0, "FIRST", true, accent);
    add_row(R_UNDO, 0, "UNDO", false, accent);
    add_row(R_TRIGGERS, 0, "TRIGGERS", true, lv_color_hex(0xf2c14e));
    if (one_player_dial()) {
        add_row(R_TABLE, 0, "PLAYERS", true, accent);
        uint8_t n = turns_seat_count(g_game);
        if (n >= 3) {
            for (uint8_t s = 1; s < n; s++) {
                if (dial_link_seat_life(s, nullptr)) continue;   /* its own dial says if it's out */
                char name[8];
                seat_name(s, name, sizeof(name));
                add_row(R_OUT, s, name, true, lv_color_hex(0xff8a3d));
            }
        }
    }
    if (started) add_row(R_STOP, 0, "HOLD TO STOP", false, THEME_LIFE_CRITICAL);

    s_selected = 0;
    for (uint8_t i = 0; i < s_count; i++) {
        if (s_rows[i].kind == keep) { s_selected = i; break; }
    }
    refresh();
    if (!s_foot_busy) foot_default();
}

void turns_screen_create(lv_scr_load_anim_t anim) {
    g_game.current_screen = SCREEN_TURNS;
    s_count = 0;
    s_selected = 0;
    s_foot_busy = false;

    s_screen = dial_screen_create(screen_gesture_cb, "TURNS", &s_title);
    nav_home_set(go_back);   /* double-tap background = back to life */
    s_list = dial_list_create(s_screen);
    s_foot = dial_foot_create(s_screen);

    build_rows();
    input_driver_set_encoder_handler(encoder_handler);
    if (anim == LV_SCR_LOAD_ANIM_NONE) lv_scr_load(s_screen);
    else lv_scr_load_anim(s_screen, anim, SCREEN_SLIDE_MS, 0, true);
}

void turns_screen_release() {
    if (s_foot_timer) lv_timer_pause(s_foot_timer);
    s_foot_busy = false;
    s_screen = nullptr;
    s_title = nullptr;
    s_list = nullptr;
    s_foot = nullptr;
    for (uint8_t i = 0; i < MAX_TROWS; i++) {
        s_rows[i].row = nullptr;
        s_rows[i].value = nullptr;
    }
    s_count = 0;
}

void turns_screen_link_update(const turn_report_t *ev, bool undo) {
    if (!s_screen) return;
    schedule_rebuild();
    if (!ev) return;
    char msg[64];
    turns_describe_report(g_game, *ev, msg, sizeof(msg));
    if (undo) {
        haptic_play(HAPTIC_CLICK);
        foot_result(msg[0] ? msg : "UNDONE", THEME_LIFE_TEXT);
    } else {
        if (ev->fired) haptic_play2(HAPTIC_DOUBLE_CLICK, HAPTIC_BUZZ);
        else haptic_play(HAPTIC_DOUBLE_CLICK);
        if (msg[0]) foot_result(msg, ev->untracked_mask ? THEME_LIFE_HURT : THEME_LIFE_TEXT);
        else s_foot_busy = false;
    }
}
