/**
 * turns.h — turn tracker and per-turn life triggers for Commander.
 *
 * A C++ port of the rules in erikwallen.com's web counter engine
 * (public/magic/life/engine.js), shaped for a dial:
 *
 *   - Seats are the players at the table, in turn order. Seat s is
 *     "tracked" when this device shows that player's life
 *     (s < g_game.player_count). On the Waveshare knob the dial tracks
 *     one player (seat 0, "YOU") and the other seats are opponents whose
 *     life lives on their own dial; trigger changes for them come back in
 *     the report as reminders instead of being applied.
 *   - Passing the turn fires the active player's end-step triggers, moves
 *     to the next living seat, then fires the new active player's upkeep
 *     triggers.
 *   - Every pass can be undone. Undo puts the turn back and reverses only
 *     the life the triggers moved, so knob turns made after the pass stay.
 *
 * Pure C++ on purpose (no Arduino, no LVGL) so it builds and runs in the
 * host-side test (test/turns_test.cpp).
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include "app_state.h"

#define TURN_MAX_SEATS     MAX_PLAYERS
#define TRIG_MAX           8
#define TRIG_MAX_EFFECTS   2
#define TURN_UNDO_DEPTH    12
#define TRIG_FOREVER       (-1)
#define TRIG_MAX_TURNS     20     /* longest "lasts N times" the editor offers */
#define TRIG_MAX_AMOUNT    20
#define CMDR_LETHAL_DAMAGE 21

typedef enum : uint8_t {
    TRIG_PHASE_UPKEEP = 0,
    TRIG_PHASE_END = 1,
} trig_phase_t;

typedef enum : uint8_t {
    TRIG_WHEN_YOURS = 0,   /* only on the owner's turn */
    TRIG_WHEN_EACH = 1,    /* on every player's turn */
} trig_when_t;

typedef enum : uint8_t {
    TRIG_TGT_SELF = 0,     /* the trigger's owner */
    TRIG_TGT_EACH_OPP,     /* every living seat except the owner */
    TRIG_TGT_ACTIVE,       /* whoever's turn it is (Sulfuric Vortex style) */
    TRIG_TGT_EACH_PLAYER,  /* every living seat */
    TRIG_TGT_COUNT
} trig_target_t;

typedef struct {
    uint8_t target;   /* trig_target_t */
    int8_t amount;    /* + gain / - loss; 0 = unused slot */
    uint8_t per_opp;  /* 1: amount is multiplied by the owner's living opponents */
} trig_effect_t;

typedef struct {
    uint8_t used;
    uint8_t enabled;
    uint8_t owner;       /* seat */
    uint8_t phase;       /* trig_phase_t */
    uint8_t when;        /* trig_when_t */
    uint8_t preset;      /* TRIG_PRESETS index it was made from (0 = custom) */
    int8_t turns_left;   /* TRIG_FOREVER, or firings left before it switches off */
    trig_effect_t fx[TRIG_MAX_EFFECTS];
} trigger_t;

typedef struct {
    uint16_t number;     /* 0 = turns not started */
    uint8_t active;      /* seat whose turn it is */
    uint8_t first;       /* seat picked to go first */
    uint8_t table_size;  /* seats at the table when this device tracks one player; <2 means 2 */
    uint8_t seat_out[TURN_MAX_SEATS];  /* knocked out by hand (seats this device doesn't track) */
    trigger_t triggers[TRIG_MAX];
} turn_state_t;

extern turn_state_t g_turns;

/* What one start/pass/undo did, for the screen and the haptic buzz. */
typedef struct {
    uint8_t fired;                        /* how many triggers fired */
    int16_t seat_delta[TURN_MAX_SEATS];   /* net life change per seat from triggers */
    uint8_t untracked_mask;               /* bit s: seat s changed but this device can't apply it */
} turn_report_t;

/* ---- table ---- */

/* New game: turn 0, no triggers, empty undo. Keeps table_size. */
void turns_reset(game_state_t &g);
uint8_t turns_seat_count(const game_state_t &g);
bool turns_seat_tracked(const game_state_t &g, uint8_t seat);
bool turns_seat_out(const game_state_t &g, uint8_t seat);
void turns_set_table_size(game_state_t &g, uint8_t seats);
void turns_set_seat_out(uint8_t seat, bool out);
/* "YOU" / "OPP 1" on a one-player dial, "P1".."P4" when it tracks the table. */
void turns_seat_name(const game_state_t &g, uint8_t seat, char *buf, size_t len);

/* ---- turns ---- */

bool turns_started();
/* Turn 1 for seat `first`, firing its upkeep triggers. */
void turns_start(game_state_t &g, uint8_t first, turn_report_t *out);
/* End step of the active seat, next living seat, its upkeep. Starts the
 * game (with g_turns.first) if turns haven't started yet. */
void turns_pass(game_state_t &g, turn_report_t *out);
/* Back to "not started"; keeps triggers. Undoable. */
void turns_stop(game_state_t &g);
bool turns_can_undo();
/* Reverses the last start/pass/stop. `out` (optional) gets the life it
 * gave back, per seat, including seats this device doesn't track (those
 * are flagged in untracked_mask). Returns false when there is nothing to
 * undo. */
bool turns_undo(game_state_t &g, turn_report_t *out);
void turns_clear_undo();

/* ---- triggers ---- */

uint8_t turns_trigger_count();
/* Stores a copy; returns its slot, or -1 when all TRIG_MAX slots are used. */
int8_t turns_add_trigger(const trigger_t &t);
void turns_update_trigger(uint8_t slot, const trigger_t &t);
void turns_remove_trigger(uint8_t slot);

/* Ready-made triggers for the editor's PRESET row. Owner is filled in by
 * the editor. Index 0 is "CUSTOM". */
typedef struct {
    const char *name;
    trigger_t t;
} trig_preset_t;

extern const trig_preset_t TRIG_PRESETS[];
extern const uint8_t TRIG_PRESET_COUNT;

/* Two short lines for a trigger, e.g. "YOUR END STEP" and
 * "EACH OPP -1, YOU +1 EACH". */
void turns_describe_when(const game_state_t &g, const trigger_t &t, char *buf, size_t len);
void turns_describe_effects(const game_state_t &g, const trigger_t &t, char *buf, size_t len);
/* What a pass or undo did to life, e.g. "YOU -3, OPP 1 -2". Empty when
 * nothing changed. */
void turns_describe_report(const game_state_t &g, const turn_report_t &r, char *buf, size_t len);
