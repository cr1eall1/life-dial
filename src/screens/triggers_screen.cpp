#include "triggers_screen.h"
#include "turns_screen.h"
#include "counter_screen.h"
#include "../ui/dial_ui.h"
#include "../ui/theme.h"
#include "../ui/nav_home.h"
#include "../app_state.h"
#include "../turns.h"
#include "../haptic.h"
#include "../input_driver.h"
#include "../net/dial_link.h"
#include <stdio.h>
#include <string.h>

typedef enum { TM_LIST = 0, TM_EDIT } trig_mode_t;

typedef enum {
    E_PRESET = 0,
    E_OWNER,
    E_WHEN,
    E_WHO,
    E_AMOUNT,
    E_DRAIN,
    E_LASTS,
    E_SAVE,
    E_CANCEL,
    E_DELETE,
} edit_row_t;

#define ROW_ADD   0xFF          /* list mode: the "+ ADD" row */
#define MAX_XROWS 12

typedef struct {
    uint8_t kind;               /* list: trigger slot or ROW_ADD; edit: edit_row_t */
    lv_obj_t *row;
    lv_obj_t *value;            /* edit mode value label */
} xrow_t;

static lv_obj_t *s_screen = nullptr;
static lv_obj_t *s_title = nullptr;
static lv_obj_t *s_list = nullptr;
static lv_obj_t *s_foot = nullptr;
static xrow_t s_rows[MAX_XROWS];
static uint8_t s_count = 0;
static uint8_t s_selected = 0;
static trig_mode_t s_mode = TM_LIST;
static int8_t s_edit_slot = -1;     /* -1 = new trigger */
static trigger_t s_edit;
static uint8_t s_keep_kind = 0;     /* row to reselect after a rebuild */
static bool s_rebuild_pending = false;

static void build();

static void rebuild_async_cb(void *arg) {
    (void)arg;
    s_rebuild_pending = false;
    if (s_screen) build();
}

/* Never rebuild inside a row's own event: defer it. */
static void schedule_rebuild() {
    if (s_rebuild_pending) return;
    s_rebuild_pending = true;
    lv_async_call(rebuild_async_cb, nullptr);
}

static const lv_color_t COLOR_TRIGGER = lv_color_hex(0xf2c14e);

/* ---- edit values ------------------------------------------------------------ */

static bool is_value_row(uint8_t kind) { return kind <= E_LASTS; }

static bool drain_on() { return s_edit.fx[1].amount != 0; }

static void set_drain(bool on) {
    if (on) {
        s_edit.fx[1].target = TRIG_TGT_SELF;
        s_edit.fx[1].amount = (int8_t)(-s_edit.fx[0].amount);
        s_edit.fx[1].per_opp = 1;
    } else {
        memset(&s_edit.fx[1], 0, sizeof(s_edit.fx[1]));
    }
}

static void edit_value_text(uint8_t kind, char *buf, size_t len) {
    buf[0] = '\0';
    switch (kind) {
        case E_PRESET: snprintf(buf, len, "%s", TRIG_PRESETS[s_edit.preset < TRIG_PRESET_COUNT ? s_edit.preset : 0].name); break;
        case E_OWNER:  turns_seat_name(g_game, s_edit.owner, buf, len); break;
        case E_WHEN: {
            trigger_t t = s_edit;
            t.turns_left = TRIG_FOREVER;
            turns_describe_when(g_game, t, buf, len);
            break;
        }
        case E_WHO:
            switch (s_edit.fx[0].target) {
                case TRIG_TGT_SELF:      turns_seat_name(g_game, s_edit.owner, buf, len); break;
                case TRIG_TGT_EACH_OPP:  snprintf(buf, len, "EACH OPP"); break;
                case TRIG_TGT_ACTIVE:    snprintf(buf, len, "WHOSE TURN IT IS"); break;
                default:                 snprintf(buf, len, "EVERYONE"); break;
            }
            break;
        case E_AMOUNT: snprintf(buf, len, "%+d LIFE", (int)s_edit.fx[0].amount); break;
        case E_DRAIN:  snprintf(buf, len, "%s", drain_on() ? "ON" : "OFF"); break;
        case E_LASTS:
            if (s_edit.turns_left == TRIG_FOREVER) snprintf(buf, len, "ALWAYS");
            else snprintf(buf, len, "%d TIME%s", (int)s_edit.turns_left, s_edit.turns_left == 1 ? "" : "S");
            break;
        default: break;
    }
}

/* Moves one edit row a step (dir = +1/-1). Returns true when the set of
 * rows changes (the DRAIN row only shows for EACH OPP). */
static bool edit_step(uint8_t kind, int dir) {
    const uint8_t seats = turns_seat_count(g_game);
    switch (kind) {
        case E_PRESET: {
            int idx = ((int)s_edit.preset + dir + TRIG_PRESET_COUNT) % TRIG_PRESET_COUNT;
            if (idx == 0) {
                s_edit.preset = 0;      /* CUSTOM keeps what's there */
                return false;
            }
            uint8_t owner = s_edit.owner;
            uint8_t enabled = s_edit.enabled;
            s_edit = TRIG_PRESETS[idx].t;
            s_edit.owner = owner;
            s_edit.enabled = enabled ? enabled : 1;
            return true;
        }
        case E_OWNER:
            s_edit.owner = (uint8_t)((s_edit.owner + seats + dir) % seats);
            return false;
        case E_WHEN: {
            int c = (s_edit.phase & 1) + 2 * (s_edit.when & 1);
            c = (c + 4 + dir) % 4;
            s_edit.phase = (uint8_t)(c % 2);
            s_edit.when = (uint8_t)(c / 2);
            s_edit.preset = 0;
            return false;
        }
        case E_WHO: {
            uint8_t before = s_edit.fx[0].target;
            s_edit.fx[0].target = (uint8_t)((before + TRIG_TGT_COUNT + dir) % TRIG_TGT_COUNT);
            s_edit.fx[0].per_opp = 0;
            if (s_edit.fx[0].target != TRIG_TGT_EACH_OPP) set_drain(false);
            s_edit.preset = 0;
            return (before == TRIG_TGT_EACH_OPP) != (s_edit.fx[0].target == TRIG_TGT_EACH_OPP);
        }
        case E_AMOUNT: {
            int a = s_edit.fx[0].amount + dir;
            if (a == 0) a += dir;
            if (a > TRIG_MAX_AMOUNT) a = TRIG_MAX_AMOUNT;
            if (a < -TRIG_MAX_AMOUNT) a = -TRIG_MAX_AMOUNT;
            s_edit.fx[0].amount = (int8_t)a;
            if (drain_on()) set_drain(true);
            s_edit.preset = 0;
            return false;
        }
        case E_DRAIN:
            set_drain(!drain_on());
            s_edit.preset = 0;
            return false;
        case E_LASTS: {
            int v = s_edit.turns_left == TRIG_FOREVER ? 0 : s_edit.turns_left;
            v += dir;
            if (v < 0) v = 0;
            if (v > TRIG_MAX_TURNS) v = TRIG_MAX_TURNS;
            s_edit.turns_left = v == 0 ? TRIG_FOREVER : (int8_t)v;
            return false;
        }
    }
    return false;
}

/* ---- refresh ------------------------------------------------------------------ */

static void foot_preview() {
    if (!s_foot) return;
    char when[32], fx[48], buf[84];
    turns_describe_when(g_game, s_edit, when, sizeof(when));
    turns_describe_effects(g_game, s_edit, fx, sizeof(fx));
    snprintf(buf, sizeof(buf), "%s\n%s", when, fx);
    lv_label_set_text(s_foot, buf);
}

static void refresh() {
    if (!s_screen) return;
    char buf[32];
    for (uint8_t i = 0; i < s_count; i++) {
        xrow_t &r = s_rows[i];
        bool dim = false;
        if (s_mode == TM_LIST && r.kind != ROW_ADD) dim = !g_turns.triggers[r.kind].enabled;
        if (s_mode == TM_EDIT && r.value) {
            edit_value_text(r.kind, buf, sizeof(buf));
            lv_label_set_text(r.value, buf);
        }
        dial_row_style(r.row, i == s_selected, dim);
    }
    if (s_mode == TM_EDIT) foot_preview();
}

static void select_row(uint8_t idx) {
    if (idx >= s_count) return;
    s_selected = idx;
    refresh();
    lv_obj_scroll_to_view(s_rows[idx].row, LV_ANIM_ON);
}

/* ---- mode changes ------------------------------------------------------------- */

static void open_editor(int8_t slot) {
    s_mode = TM_EDIT;
    s_edit_slot = slot;
    if (slot >= 0) {
        s_edit = g_turns.triggers[slot];
    } else {
        s_edit = TRIG_PRESETS[1].t;   /* a useful start; the knob scrolls presets right away */
        s_edit.owner = 0;
    }
    s_keep_kind = E_PRESET;
    schedule_rebuild();
}

static void back_to_list(uint8_t keep) {
    s_mode = TM_LIST;
    s_keep_kind = keep;
    schedule_rebuild();
}

static void go_turns() {
    turns_screen_create();
    triggers_screen_release();
}

static void go_home() {
    counter_screen_create_anim(LV_SCR_LOAD_ANIM_FADE_ON);
    triggers_screen_release();
}

/* ---- events ------------------------------------------------------------------- */

static void row_click_cb(lv_event_t *e) {
    if (!s_screen || dial_was_swipe()) return;
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_count) return;
    uint8_t kind = s_rows[idx].kind;

    if (s_mode == TM_LIST) {
        open_editor(kind == ROW_ADD ? -1 : (int8_t)kind);
        return;
    }

    switch (kind) {
        case E_SAVE: {
            s_edit.used = 1;
            s_edit.enabled = 1;      /* saving switches it (back) on */
            int8_t slot = s_edit_slot;
            if (slot >= 0) tc_update_trigger((uint8_t)slot, s_edit);
            else slot = tc_add_trigger(s_edit);   /* -1 when a linked host adds it */
            haptic_play(HAPTIC_CLICK);
            back_to_list(slot >= 0 ? (uint8_t)slot : ROW_ADD);
            return;
        }
        case E_CANCEL:
            back_to_list(s_edit_slot >= 0 ? (uint8_t)s_edit_slot : ROW_ADD);
            return;
        case E_DELETE:
            if (s_foot) lv_label_set_text(s_foot, "HOLD TO DELETE");
            select_row(idx);
            return;
        default:
            break;
    }
    /* Value rows: first tap selects, a tap on the selected row steps it. */
    if (idx != s_selected) {
        select_row(idx);
    } else if (edit_step(kind, +1)) {
        s_keep_kind = kind;
        schedule_rebuild();
    } else {
        refresh();
    }
}

static void row_hold_cb(lv_event_t *e) {
    if (!s_screen) return;
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    if (idx >= s_count) return;
    uint8_t kind = s_rows[idx].kind;

    if (s_mode == TM_LIST) {
        if (kind == ROW_ADD) return;
        tc_toggle_trigger(kind);   /* an expired one switched on gets one more firing */
        haptic_play(HAPTIC_CLICK);
        s_keep_kind = kind;
        schedule_rebuild();
        return;
    }
    if (kind == E_DELETE && s_edit_slot >= 0) {
        tc_remove_trigger((uint8_t)s_edit_slot);
        haptic_play(HAPTIC_DOUBLE_CLICK);
        back_to_list(ROW_ADD);
    }
}

static void screen_gesture_cb(lv_event_t *e) {
    (void)e;
    if (!s_screen || !dial_was_swipe()) return;
    if (s_mode == TM_EDIT) back_to_list(s_edit_slot >= 0 ? (uint8_t)s_edit_slot : ROW_ADD);   /* swipe = cancel */
    else go_turns();
}

static void encoder_handler(input_encoder_event_t evt, int16_t data) {
    if (g_game.current_screen != SCREEN_TRIGGERS || !s_screen) return;
    if (evt != INPUT_ENC_TURN || s_count == 0 || data == 0 || s_rebuild_pending) return;
    int dir = data > 0 ? 1 : -1;
    uint8_t kind = s_rows[s_selected].kind;
    if (s_mode == TM_EDIT && is_value_row(kind)) {
        if (edit_step(kind, dir)) {
            s_keep_kind = kind;
            schedule_rebuild();
        } else {
            refresh();
        }
        return;
    }
    int next = (int)s_selected + dir;
    if (next >= 0 && next < s_count) select_row((uint8_t)next);
}

/* ---- layout -------------------------------------------------------------------- */

static xrow_t *new_row(uint8_t kind, lv_coord_t h, lv_color_t accent) {
    if (s_count >= MAX_XROWS) return nullptr;
    uint8_t idx = s_count++;
    xrow_t &r = s_rows[idx];
    r.kind = kind;
    r.value = nullptr;
    r.row = dial_row_create(s_list, h, accent, row_click_cb, row_hold_cb, idx);
    return &r;
}

static void build_list() {
    char when[40], fx[48];
    for (uint8_t slot = 0; slot < TRIG_MAX; slot++) {
        const trigger_t &t = g_turns.triggers[slot];
        if (!t.used) continue;
        xrow_t *r = new_row(slot, DIAL_ROW_H2, COLOR_TRIGGER);
        if (!r) break;
        turns_describe_when(g_game, t, when, sizeof(when));
        if (!t.enabled) strncat(when, " (OFF)", sizeof(when) - strlen(when) - 1);
        turns_describe_effects(g_game, t, fx, sizeof(fx));
        dial_row_label(r->row, when, &lv_font_montserrat_14, COLOR_TRIGGER, LV_ALIGN_TOP_LEFT, 22, 7);
        dial_row_label(r->row, fx, &lv_font_montserrat_16, THEME_LIFE_TEXT, LV_ALIGN_BOTTOM_LEFT, 22, -7);
    }
    if (turns_trigger_count() < TRIG_MAX) {
        xrow_t *r = new_row(ROW_ADD, DIAL_ROW_H, THEME_GAIN);
        if (r) dial_row_label(r->row, "+ ADD", &font_bold_24, THEME_GAIN, LV_ALIGN_CENTER, 0, 0);
    }
    if (s_title) lv_label_set_text(s_title, "TRIGGERS");
    if (s_foot) {
        lv_obj_set_style_text_font(s_foot, &lv_font_montserrat_16, 0);
        lv_label_set_text(s_foot, turns_trigger_count() ? "TAP TO EDIT\nHOLD FOR ON/OFF" : "NONE YET");
    }
}

static void edit_row(uint8_t kind, const char *name, lv_color_t accent) {
    xrow_t *r = new_row(kind, DIAL_ROW_H2, accent);
    if (!r) return;
    dial_row_label(r->row, name, &lv_font_montserrat_12, accent, LV_ALIGN_TOP_LEFT, 24, 6);
    r->value = dial_row_label(r->row, "", &lv_font_montserrat_20, THEME_LIFE_TEXT, LV_ALIGN_BOTTOM_LEFT, 24, -6);
}

static void action_row(uint8_t kind, const char *text, lv_color_t color) {
    xrow_t *r = new_row(kind, DIAL_ROW_H, color);
    if (r) dial_row_label(r->row, text, &font_bold_24, color, LV_ALIGN_CENTER, 0, 0);
}

static void build_editor() {
    const lv_color_t accent = theme_accent();
    edit_row(E_PRESET, "PRESET", COLOR_TRIGGER);
    edit_row(E_OWNER, "WHOSE CARD", accent);
    edit_row(E_WHEN, "WHEN", accent);
    edit_row(E_WHO, "WHO", accent);
    edit_row(E_AMOUNT, "AMOUNT", accent);
    if (s_edit.fx[0].target == TRIG_TGT_EACH_OPP) edit_row(E_DRAIN, "OWNER GAINS IT BACK", accent);
    edit_row(E_LASTS, "LASTS", accent);
    action_row(E_SAVE, "SAVE", THEME_GAIN);
    action_row(E_CANCEL, "CANCEL", THEME_LIFE_TEXT);
    if (s_edit_slot >= 0) action_row(E_DELETE, "HOLD TO DELETE", THEME_LIFE_CRITICAL);
    if (s_title) lv_label_set_text(s_title, s_edit_slot >= 0 ? "EDIT" : "NEW TRIGGER");
    if (s_foot) lv_obj_set_style_text_font(s_foot, &lv_font_montserrat_14, 0);
}

static void build() {
    if (!s_list) return;
    lv_obj_clean(s_list);
    s_count = 0;
    if (s_mode == TM_EDIT) build_editor();
    else build_list();

    s_selected = 0;
    for (uint8_t i = 0; i < s_count; i++) {
        if (s_rows[i].kind == s_keep_kind) { s_selected = i; break; }
    }
    refresh();
    if (s_count) lv_obj_scroll_to_view(s_rows[s_selected].row, LV_ANIM_OFF);
}

void triggers_screen_create() {
    g_game.current_screen = SCREEN_TRIGGERS;
    s_mode = TM_LIST;
    s_count = 0;
    s_selected = 0;
    s_keep_kind = 0;
    s_edit_slot = -1;

    s_screen = dial_screen_create(screen_gesture_cb, "TRIGGERS", &s_title);
    nav_home_set(go_home);   /* double-tap background = back to life */
    s_list = dial_list_create(s_screen);
    s_foot = dial_foot_create(s_screen);

    build();
    input_driver_set_encoder_handler(encoder_handler);
    lv_scr_load_anim(s_screen, LV_SCR_LOAD_ANIM_FADE_ON, SCREEN_SLIDE_MS, 0, true);
}

void triggers_screen_release() {
    s_screen = nullptr;
    s_title = nullptr;
    s_list = nullptr;
    s_foot = nullptr;
    for (uint8_t i = 0; i < MAX_XROWS; i++) {
        s_rows[i].row = nullptr;
        s_rows[i].value = nullptr;
    }
    s_count = 0;
}

void triggers_screen_link_update() {
    /* Redraw the list; an edit in progress is left alone. */
    if (s_screen && s_mode == TM_LIST) schedule_rebuild();
}
