/**
 * Host-side checks for src/turns.cpp (no board needed).
 *
 *   python -m ziglang c++ -std=c++17 -I src tools/turns_test/turns_test.cpp src/turns.cpp -o turns_test.exe
 *   ./turns_test.exe
 *
 * Any C++17 compiler works (g++, clang++). The first part mirrors
 * erikwallen.com's scripts/life-engine-test.mjs so the dial and the web
 * counter follow the same rules.
 */

#include "../../src/turns.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_failed = 0;

#define CHECK_EQ(actual, expected) do {                                         \
    long _a = (long)(actual), _e = (long)(expected);                            \
    if (_a != _e) {                                                             \
        printf("FAIL line %d: %s = %ld, expected %ld\n", __LINE__, #actual, _a, _e); \
        s_failed++;                                                             \
    }                                                                           \
} while (0)

#define CHECK_STR(actual, expected) do {                                        \
    if (strcmp((actual), (expected)) != 0) {                                    \
        printf("FAIL line %d: \"%s\", expected \"%s\"\n", __LINE__, (actual), (expected)); \
        s_failed++;                                                             \
    }                                                                           \
} while (0)

static game_state_t new_game(uint8_t players, uint8_t table_size) {
    game_state_t g;
    memset(&g, 0, sizeof(g));
    g.player_count = players;
    g.starting_life = 40;
    for (uint8_t i = 0; i < MAX_PLAYERS; i++) {
        g.players[i].life = 40;
        g.players[i].active = i < players;
    }
    g_turns.table_size = table_size;
    turns_reset(g);
    return g;
}

static trigger_t trig(uint8_t owner, uint8_t phase, uint8_t when, trig_effect_t a,
                      trig_effect_t b = {0, 0, 0}, int8_t turns_left = TRIG_FOREVER) {
    trigger_t t;
    memset(&t, 0, sizeof(t));
    t.used = 1;
    t.enabled = 1;
    t.owner = owner;
    t.phase = phase;
    t.when = when;
    t.turns_left = turns_left;
    t.fx[0] = a;
    t.fx[1] = b;
    return t;
}

static trig_effect_t fx(uint8_t target, int8_t amount, uint8_t per_opp = 0) {
    trig_effect_t e = {target, amount, per_opp};
    return e;
}

/* ---- same story as the web engine's test --------------------------------- */
static void test_matches_web_engine() {
    game_state_t g = new_game(2, 2);   /* A = seat 0, B = seat 1, both tracked */
    turn_report_t r;

    /* A: lose 1 on your upkeep. B: drain each opponent 1 at B's end step. */
    turns_add_trigger(trig(0, TRIG_PHASE_UPKEEP, TRIG_WHEN_YOURS, fx(TRIG_TGT_SELF, -1)));
    turns_add_trigger(trig(1, TRIG_PHASE_END, TRIG_WHEN_YOURS, fx(TRIG_TGT_EACH_OPP, -1), fx(TRIG_TGT_SELF, 1, 1)));

    turns_start(g, 0, &r);                 /* A's turn 1 upkeep: Arena */
    CHECK_EQ(g.players[0].life, 39);
    CHECK_EQ(g.players[1].life, 40);
    CHECK_EQ(r.fired, 1);

    turns_pass(g, &r);                     /* A end (nothing), B upkeep (nothing) */
    CHECK_EQ(g.players[0].life, 39);
    CHECK_EQ(g_turns.number, 2);
    CHECK_EQ(g_turns.active, 1);

    turns_pass(g, &r);                     /* B end: drain; A upkeep: Arena */
    CHECK_EQ(g.players[0].life, 37);
    CHECK_EQ(g.players[1].life, 41);
    CHECK_EQ(r.fired, 2);
    CHECK_EQ(r.untracked_mask, 0);

    CHECK_EQ(turns_undo(g, &r), 1);        /* undo puts the whole turn back */
    CHECK_EQ(g.players[0].life, 39);
    CHECK_EQ(g.players[1].life, 40);
    CHECK_EQ(g_turns.number, 2);
    CHECK_EQ(g_turns.active, 1);

    /* "Each upkeep" hits the active player. */
    turns_add_trigger(trig(1, TRIG_PHASE_UPKEEP, TRIG_WHEN_EACH, fx(TRIG_TGT_ACTIVE, -2)));
    turns_pass(g, &r);                     /* B end: drain (A 38, B 41); A upkeep: Arena + Vortex (A 35) */
    CHECK_EQ(g.players[0].life, 35);
    CHECK_EQ(g.players[1].life, 41);

    /* A limited trigger turns itself off. */
    int8_t twice = turns_add_trigger(trig(0, TRIG_PHASE_UPKEEP, TRIG_WHEN_EACH, fx(TRIG_TGT_SELF, 5), fx(0, 0), 2));
    turns_pass(g, &r);
    turns_pass(g, &r);
    CHECK_EQ(g_turns.triggers[twice].enabled, 0);
    CHECK_EQ(g_turns.triggers[twice].turns_left, 0);
    /* ...and undo switches it back on with one firing left. */
    turns_undo(g, &r);
    CHECK_EQ(g_turns.triggers[twice].enabled, 1);
    CHECK_EQ(g_turns.triggers[twice].turns_left, 1);
}

static void test_three_players_and_knockouts() {
    game_state_t g = new_game(3, 2);
    turn_report_t r;
    /* 21 commander damage knocks B out. */
    g.players[1].commander_damage[0] = 21;
    g.players[1].life = 19;
    CHECK_EQ(turns_seat_out(g, 1), 1);

    turns_start(g, 0, &r);
    turns_pass(g, &r);                     /* turn order skips B */
    CHECK_EQ(g_turns.active, 2);

    /* each_opponent skips players who are out */
    turns_add_trigger(trig(2, TRIG_PHASE_END, TRIG_WHEN_YOURS, fx(TRIG_TGT_EACH_OPP, -3)));
    turns_pass(g, &r);
    CHECK_EQ(g.players[0].life, 37);
    CHECK_EQ(g.players[1].life, 19);
    CHECK_EQ(g_turns.active, 0);

    /* poison 10 is out too */
    g.players[2].poison = 10;
    CHECK_EQ(turns_seat_out(g, 2), 1);
}

/* ---- the one-player dial ---------------------------------------------------- */
static void test_one_player_dial() {
    game_state_t g = new_game(1, 2);       /* this dial tracks YOU (seat 0); OPP 1 is seat 1 */
    turn_report_t r;
    CHECK_EQ(turns_seat_count(g), 2);
    CHECK_EQ(turns_seat_tracked(g, 1), 0);

    turns_add_trigger(trig(0, TRIG_PHASE_UPKEEP, TRIG_WHEN_YOURS, fx(TRIG_TGT_SELF, -1)));              /* my Arena */
    turns_add_trigger(trig(1, TRIG_PHASE_UPKEEP, TRIG_WHEN_EACH, fx(TRIG_TGT_ACTIVE, -2)));             /* their Vortex */
    turns_add_trigger(trig(0, TRIG_PHASE_END, TRIG_WHEN_YOURS, fx(TRIG_TGT_EACH_OPP, -1), fx(TRIG_TGT_SELF, 1, 1))); /* my drain */

    turns_start(g, 1, &r);                 /* opponent first: Vortex hits them, not me */
    CHECK_EQ(g.players[0].life, 40);
    CHECK_EQ(r.seat_delta[1], -2);
    CHECK_EQ(r.untracked_mask, 0x02);

    turns_pass(g, &r);                     /* my upkeep: Arena -1, Vortex -2 */
    CHECK_EQ(g.players[0].life, 37);
    CHECK_EQ(r.seat_delta[0], -3);
    CHECK_EQ(r.untracked_mask, 0);

    g.players[0].life -= 3;                /* knob turns during my turn */
    turns_pass(g, &r);                     /* my end: drain (+1 me, -1 them); their upkeep: Vortex on them */
    CHECK_EQ(g.players[0].life, 35);
    CHECK_EQ(r.seat_delta[1], -3);
    CHECK_EQ(r.untracked_mask, 0x02);

    char msg[48];
    turns_describe_report(g, r, msg, sizeof(msg));
    CHECK_STR(msg, "YOU +1, OPP 1 -3");

    turns_undo(g, &r);                     /* gives back only what triggers moved */
    CHECK_EQ(g.players[0].life, 34);
    CHECK_EQ(r.seat_delta[0], -1);
    CHECK_EQ(r.seat_delta[1], 3);          /* the opponent's give-back, for a linked dial */
    CHECK_EQ(r.untracked_mask, 0x02);
    turns_undo(g, &r);
    CHECK_EQ(g.players[0].life, 37);       /* the manual -3 stays */
    CHECK_EQ(g_turns.number, 1);
    CHECK_EQ(g_turns.active, 1);
}

static void test_table_of_four_with_knockout() {
    game_state_t g = new_game(1, 4);
    turn_report_t r;
    CHECK_EQ(turns_seat_count(g), 4);
    turns_set_seat_out(2, true);           /* OPP 2 is out */
    turns_add_trigger(trig(0, TRIG_PHASE_END, TRIG_WHEN_YOURS, fx(TRIG_TGT_EACH_OPP, -1), fx(TRIG_TGT_SELF, 1, 1)));
    turns_start(g, 0, &r);
    turns_pass(g, &r);                     /* my end: 2 living opps, +2 me */
    CHECK_EQ(g.players[0].life, 42);
    CHECK_EQ(r.untracked_mask, 0x0A);      /* OPP 1 and OPP 3 */
    CHECK_EQ(g_turns.active, 1);
    turns_pass(g, &r);
    CHECK_EQ(g_turns.active, 3);           /* skips OPP 2 */
    turns_pass(g, &r);
    CHECK_EQ(g_turns.active, 0);
    CHECK_EQ(g_turns.number, 4);
}

static void test_stop_remove_and_undo_depth() {
    game_state_t g = new_game(1, 2);
    turn_report_t r;
    int8_t slot = turns_add_trigger(trig(0, TRIG_PHASE_UPKEEP, TRIG_WHEN_EACH, fx(TRIG_TGT_SELF, -1), fx(0, 0), 3));
    turns_start(g, 0, &r);
    CHECK_EQ(g_turns.triggers[slot].turns_left, 2);

    /* Removing a trigger, then reusing its slot: undo must not touch the newcomer. */
    turns_remove_trigger((uint8_t)slot);
    int8_t again = turns_add_trigger(trig(0, TRIG_PHASE_END, TRIG_WHEN_YOURS, fx(TRIG_TGT_SELF, 2), fx(0, 0), 5));
    CHECK_EQ(again, slot);
    turns_undo(g, &r);
    CHECK_EQ(g_turns.triggers[slot].turns_left, 5);
    CHECK_EQ(g.players[0].life, 40);       /* the life it moved still comes back */
    CHECK_EQ(turns_started(), 0);

    /* Stop is undoable. */
    turns_start(g, 1, &r);
    turns_pass(g, &r);
    turns_stop(g);
    CHECK_EQ(turns_started(), 0);
    turns_undo(g, &r);
    CHECK_EQ(g_turns.number, 2);
    CHECK_EQ(g_turns.active, 0);

    /* Undo keeps the last TURN_UNDO_DEPTH steps. */
    turns_clear_undo();
    for (int i = 0; i < TURN_UNDO_DEPTH + 5; i++) turns_pass(g, &r);
    int undos = 0;
    while (turns_undo(g, &r)) undos++;
    CHECK_EQ(undos, TURN_UNDO_DEPTH);

    /* All slots full: adding fails. */
    turns_reset(g);
    for (int i = 0; i < TRIG_MAX; i++) turns_add_trigger(trig(0, 0, 0, fx(0, -1)));
    CHECK_EQ(turns_add_trigger(trig(0, 0, 0, fx(0, -1))), -1);
    CHECK_EQ(turns_trigger_count(), TRIG_MAX);
    turns_reset(g);
    CHECK_EQ(turns_trigger_count(), 0);
    CHECK_EQ(g_turns.table_size, 2);       /* new game keeps the table size */
}

static void test_descriptions() {
    game_state_t g = new_game(1, 3);
    char a[40], b[48];
    trigger_t drain = TRIG_PRESETS[3].t;
    turns_describe_when(g, drain, a, sizeof(a));
    turns_describe_effects(g, drain, b, sizeof(b));
    CHECK_STR(a, "YOUR END STEP");
    CHECK_STR(b, "EACH OPP -1, YOU +1/OPP");

    trigger_t vortex = TRIG_PRESETS[5].t;
    vortex.owner = 2;
    vortex.turns_left = 3;
    turns_describe_when(g, vortex, a, sizeof(a));
    turns_describe_effects(g, vortex, b, sizeof(b));
    CHECK_STR(a, "EACH UPKEEP - 3 LEFT");
    CHECK_STR(b, "ACTIVE -2");

    trigger_t theirs = TRIG_PRESETS[1].t;
    theirs.owner = 1;
    turns_describe_when(g, theirs, a, sizeof(a));
    turns_describe_effects(g, theirs, b, sizeof(b));
    CHECK_STR(a, "OPP 1 UPKEEP");
    CHECK_STR(b, "OPP 1 -1");

    game_state_t table = new_game(3, 2);
    turns_describe_when(table, theirs, a, sizeof(a));
    CHECK_STR(a, "P2 UPKEEP");

    for (uint8_t i = 0; i < TRIG_PRESET_COUNT; i++) CHECK_EQ(TRIG_PRESETS[i].t.preset, i);
}

int main() {
    test_matches_web_engine();
    test_three_players_and_knockouts();
    test_one_player_dial();
    test_table_of_four_with_knockout();
    test_stop_remove_and_undo_depth();
    test_descriptions();
    if (s_failed) {
        printf("turns: %d check(s) failed\n", s_failed);
        return 1;
    }
    printf("turns: all checks passed\n");
    return 0;
}
