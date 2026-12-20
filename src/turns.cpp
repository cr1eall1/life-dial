#include "turns.h"
#include <stdio.h>
#include <string.h>

turn_state_t g_turns = {};

/* One undoable step. Undo restores the turn and gives back exactly the
 * life the triggers moved on tracked seats, so manual knob changes made
 * after the pass are kept. */
typedef struct {
    uint16_t number;
    uint8_t active;
    uint8_t fired_mask;     /* bit = trigger slot that fired */
    uint8_t expired_mask;   /* bit = trigger slot switched off because it ran out */
    int16_t applied[TURN_MAX_SEATS];   /* life moved on seats this device tracks */
    int16_t moved[TURN_MAX_SEATS];     /* life moved on every seat (for linked dials) */
} undo_entry_t;

static undo_entry_t s_undo[TURN_UNDO_DEPTH];
static uint8_t s_undo_count = 0;

static_assert(TRIG_MAX <= 8, "fired/expired masks are 8 bits");
static_assert(TURN_MAX_SEATS <= 8, "seat masks are 8 bits");

/* ---- presets ------------------------------------------------------------- */

#define FX(tgt, amt, per) {(uint8_t)(tgt), (int8_t)(amt), (uint8_t)(per)}
#define NOFX FX(0, 0, 0)
#define PRESET(idx, phase, when, fx0, fx1) \
    {1, 1, 0, (uint8_t)(phase), (uint8_t)(when), (uint8_t)(idx), TRIG_FOREVER, {fx0, fx1}}

const trig_preset_t TRIG_PRESETS[] = {
    {"CUSTOM",           PRESET(0, TRIG_PHASE_UPKEEP, TRIG_WHEN_YOURS, FX(TRIG_TGT_SELF, -1, 0), NOFX)},
    /* Phyrexian Arena, Dark Confidant style */
    {"LOSE 1 MY UPKEEP", PRESET(1, TRIG_PHASE_UPKEEP, TRIG_WHEN_YOURS, FX(TRIG_TGT_SELF, -1, 0), NOFX)},
    {"GAIN 1 MY UPKEEP", PRESET(2, TRIG_PHASE_UPKEEP, TRIG_WHEN_YOURS, FX(TRIG_TGT_SELF, 1, 0), NOFX)},
    /* "each opponent loses 1 and you gain that much" */
    {"DRAIN 1 MY END",   PRESET(3, TRIG_PHASE_END, TRIG_WHEN_YOURS, FX(TRIG_TGT_EACH_OPP, -1, 0), FX(TRIG_TGT_SELF, 1, 1))},
    {"OPPS LOSE 1",      PRESET(4, TRIG_PHASE_UPKEEP, TRIG_WHEN_YOURS, FX(TRIG_TGT_EACH_OPP, -1, 0), NOFX)},
    /* Sulfuric Vortex: each player's upkeep, 2 to that player */
    {"VORTEX 2 EACH",    PRESET(5, TRIG_PHASE_UPKEEP, TRIG_WHEN_EACH, FX(TRIG_TGT_ACTIVE, -2, 0), NOFX)},
    {"ALL LOSE 1",       PRESET(6, TRIG_PHASE_UPKEEP, TRIG_WHEN_YOURS, FX(TRIG_TGT_EACH_PLAYER, -1, 0), NOFX)},
    {"GAIN 2 MY END",    PRESET(7, TRIG_PHASE_END, TRIG_WHEN_YOURS, FX(TRIG_TGT_SELF, 2, 0), NOFX)},
};
const uint8_t TRIG_PRESET_COUNT = sizeof(TRIG_PRESETS) / sizeof(TRIG_PRESETS[0]);

/* ---- seats ----------------------------------------------------------------- */

uint8_t turns_seat_count(const game_state_t &g) {
    if (g.player_count >= 2) return g.player_count;
    uint8_t n = g_turns.table_size < 2 ? 2 : g_turns.table_size;
    return n > TURN_MAX_SEATS ? TURN_MAX_SEATS : n;
}

bool turns_seat_tracked(const game_state_t &g, uint8_t seat) {
    return seat < g.player_count;
}

bool turns_seat_out(const game_state_t &g, uint8_t seat) {
    if (seat >= turns_seat_count(g)) return true;
    if (!turns_seat_tracked(g, seat)) return g_turns.seat_out[seat] != 0;
    const player_state_t &p = g.players[seat];
    if (p.life <= 0 || p.poison >= POISON_DEATH_THRESHOLD) return true;
    for (uint8_t i = 0; i < MAX_PLAYERS; i++) {
        if (p.commander_damage[i] >= CMDR_LETHAL_DAMAGE) return true;
    }
    return false;
}

static uint8_t out_mask(const game_state_t &g) {
    uint8_t m = 0;
    for (uint8_t s = 0; s < TURN_MAX_SEATS; s++) {
        if (turns_seat_out(g, s)) m |= (uint8_t)(1u << s);
    }
    return m;
}

void turns_set_table_size(game_state_t &g, uint8_t seats) {
    if (seats < 2) seats = 2;
    if (seats > TURN_MAX_SEATS) seats = TURN_MAX_SEATS;
    g_turns.table_size = seats;
    uint8_t n = turns_seat_count(g);
    if (g_turns.active >= n) g_turns.active = 0;
    if (g_turns.first >= n) g_turns.first = 0;
}

void turns_set_seat_out(uint8_t seat, bool out) {
    if (seat < TURN_MAX_SEATS) g_turns.seat_out[seat] = out ? 1 : 0;
}

void turns_seat_name(const game_state_t &g, uint8_t seat, char *buf, size_t len) {
    if (g.player_count >= 2) {
        snprintf(buf, len, "P%u", (unsigned)(seat + 1));
    } else if (seat == 0) {
        snprintf(buf, len, "YOU");
    } else {
        snprintf(buf, len, "OPP %u", (unsigned)seat);
    }
}

/* ---- undo stack ------------------------------------------------------------ */

static void push_undo(const undo_entry_t &e) {
    if (s_undo_count == TURN_UNDO_DEPTH) {
        memmove(&s_undo[0], &s_undo[1], sizeof(undo_entry_t) * (TURN_UNDO_DEPTH - 1));
        s_undo_count--;
    }
    s_undo[s_undo_count++] = e;
}

static undo_entry_t begin_undo() {
    undo_entry_t e;
    memset(&e, 0, sizeof(e));
    e.number = g_turns.number;
    e.active = g_turns.active;
    return e;
}

void turns_clear_undo() { s_undo_count = 0; }
bool turns_can_undo() { return s_undo_count > 0; }

/* ---- firing ---------------------------------------------------------------- */

static bool hits(uint8_t target, uint8_t seat, uint8_t owner, uint8_t active) {
    switch (target) {
        case TRIG_TGT_SELF:        return seat == owner;
        case TRIG_TGT_EACH_OPP:    return seat != owner;
        case TRIG_TGT_ACTIVE:      return seat == active;
        case TRIG_TGT_EACH_PLAYER: return true;
    }
    return false;
}

/* Fires every enabled trigger for `phase` on the active seat's turn. Who is
 * out is fixed at the start of the phase, like the web engine (a player
 * knocked out by one trigger still takes the rest of that phase). */
static void fire(game_state_t &g, uint8_t phase, turn_report_t &r, undo_entry_t &u) {
    const uint8_t n = turns_seat_count(g);
    const uint8_t outm = out_mask(g);
    const uint8_t active = g_turns.active;

    for (uint8_t slot = 0; slot < TRIG_MAX; slot++) {
        trigger_t &t = g_turns.triggers[slot];
        if (!t.used || !t.enabled || t.phase != phase) continue;
        if (t.owner >= n || (outm & (1u << t.owner))) continue;
        if (t.when == TRIG_WHEN_YOURS && t.owner != active) continue;

        uint8_t living_opps = 0;
        for (uint8_t s = 0; s < n; s++) {
            if (s != t.owner && !(outm & (1u << s))) living_opps++;
        }

        for (uint8_t f = 0; f < TRIG_MAX_EFFECTS; f++) {
            const trig_effect_t &fx = t.fx[f];
            if (fx.amount == 0) continue;
            int16_t amount = (int16_t)fx.amount * (fx.per_opp ? living_opps : 1);
            if (amount == 0) continue;
            for (uint8_t s = 0; s < n; s++) {
                if (outm & (1u << s)) continue;
                if (!hits(fx.target, s, t.owner, active)) continue;
                r.seat_delta[s] += amount;
                u.moved[s] += amount;
                if (turns_seat_tracked(g, s)) {
                    g.players[s].life += amount;
                    u.applied[s] += amount;
                } else {
                    r.untracked_mask |= (uint8_t)(1u << s);
                }
            }
        }

        r.fired++;
        u.fired_mask |= (uint8_t)(1u << slot);
        if (t.turns_left != TRIG_FOREVER) {
            t.turns_left--;
            if (t.turns_left <= 0) {
                t.turns_left = 0;
                t.enabled = 0;
                u.expired_mask |= (uint8_t)(1u << slot);
            }
        }
    }
}

static uint8_t next_living(const game_state_t &g, uint8_t from) {
    const uint8_t n = turns_seat_count(g);
    for (uint8_t step = 1; step <= n; step++) {
        uint8_t s = (uint8_t)((from + step) % n);
        if (!turns_seat_out(g, s)) return s;
    }
    return from;
}

static void clear_report(turn_report_t *out) {
    if (out) memset(out, 0, sizeof(*out));
}

/* ---- turns ----------------------------------------------------------------- */

void turns_reset(game_state_t &g) {
    (void)g;
    uint8_t keep_table = g_turns.table_size;
    memset(&g_turns, 0, sizeof(g_turns));
    g_turns.table_size = keep_table;
    turns_clear_undo();
}

bool turns_started() { return g_turns.number > 0; }

void turns_start(game_state_t &g, uint8_t first, turn_report_t *out) {
    turn_report_t r;
    clear_report(&r);
    undo_entry_t u = begin_undo();

    uint8_t n = turns_seat_count(g);
    if (first >= n) first = 0;
    g_turns.first = first;
    g_turns.active = first;
    g_turns.number = 1;
    fire(g, TRIG_PHASE_UPKEEP, r, u);

    push_undo(u);
    if (out) *out = r;
}

void turns_pass(game_state_t &g, turn_report_t *out) {
    if (g_turns.number == 0) {
        turns_start(g, g_turns.first, out);
        return;
    }
    turn_report_t r;
    clear_report(&r);
    undo_entry_t u = begin_undo();

    fire(g, TRIG_PHASE_END, r, u);
    g_turns.active = next_living(g, g_turns.active);
    if (g_turns.number < UINT16_MAX) g_turns.number++;
    fire(g, TRIG_PHASE_UPKEEP, r, u);

    push_undo(u);
    if (out) *out = r;
}

void turns_stop(game_state_t &g) {
    (void)g;
    if (g_turns.number == 0) return;
    push_undo(begin_undo());
    g_turns.number = 0;
    g_turns.active = g_turns.first;
}

bool turns_undo(game_state_t &g, turn_report_t *out) {
    clear_report(out);
    if (s_undo_count == 0) return false;
    const undo_entry_t u = s_undo[--s_undo_count];

    g_turns.number = u.number;
    g_turns.active = u.active;
    for (uint8_t slot = 0; slot < TRIG_MAX; slot++) {
        uint8_t bit = (uint8_t)(1u << slot);
        trigger_t &t = g_turns.triggers[slot];
        if (!(u.fired_mask & bit) || !t.used) continue;
        if (t.turns_left != TRIG_FOREVER) t.turns_left++;
        if (u.expired_mask & bit) t.enabled = 1;
    }
    for (uint8_t s = 0; s < TURN_MAX_SEATS; s++) {
        if (u.applied[s] != 0 && turns_seat_tracked(g, s)) g.players[s].life -= u.applied[s];
        /* Every seat's give-back, so a linked dial can return its own. */
        if (out && u.moved[s] != 0) {
            out->seat_delta[s] = -u.moved[s];
            if (!turns_seat_tracked(g, s)) out->untracked_mask |= (uint8_t)(1u << s);
        }
    }
    return true;
}

/* ---- triggers -------------------------------------------------------------- */

uint8_t turns_trigger_count() {
    uint8_t c = 0;
    for (uint8_t i = 0; i < TRIG_MAX; i++) {
        if (g_turns.triggers[i].used) c++;
    }
    return c;
}

int8_t turns_add_trigger(const trigger_t &t) {
    for (uint8_t i = 0; i < TRIG_MAX; i++) {
        if (g_turns.triggers[i].used) continue;
        g_turns.triggers[i] = t;
        g_turns.triggers[i].used = 1;
        return (int8_t)i;
    }
    return -1;
}

void turns_update_trigger(uint8_t slot, const trigger_t &t) {
    if (slot >= TRIG_MAX || !g_turns.triggers[slot].used) return;
    g_turns.triggers[slot] = t;
    g_turns.triggers[slot].used = 1;
}

void turns_remove_trigger(uint8_t slot) {
    if (slot >= TRIG_MAX) return;
    memset(&g_turns.triggers[slot], 0, sizeof(trigger_t));
    /* A later trigger may reuse this slot: make sure an undo of an earlier
     * pass never touches it. */
    uint8_t keep = (uint8_t)~(1u << slot);
    for (uint8_t i = 0; i < s_undo_count; i++) {
        s_undo[i].fired_mask &= keep;
        s_undo[i].expired_mask &= keep;
    }
}

/* ---- descriptions ------------------------------------------------------------ */

void turns_describe_when(const game_state_t &g, const trigger_t &t, char *buf, size_t len) {
    const char *step = t.phase == TRIG_PHASE_END ? "END STEP" : "UPKEEP";
    char owner[8];
    turns_seat_name(g, t.owner, owner, sizeof(owner));
    size_t n;
    if (t.when == TRIG_WHEN_EACH) {
        n = (size_t)snprintf(buf, len, "EACH %s", step);
    } else if (g.player_count < 2 && t.owner == 0) {
        n = (size_t)snprintf(buf, len, "YOUR %s", step);
    } else {
        n = (size_t)snprintf(buf, len, "%s %s", owner, step);
    }
    if (n < len && t.turns_left != TRIG_FOREVER) {
        snprintf(buf + n, len - n, " - %d LEFT", (int)t.turns_left);
    }
}

void turns_describe_effects(const game_state_t &g, const trigger_t &t, char *buf, size_t len) {
    size_t n = 0;
    buf[0] = '\0';
    for (uint8_t f = 0; f < TRIG_MAX_EFFECTS && n < len; f++) {
        const trig_effect_t &fx = t.fx[f];
        if (fx.amount == 0) continue;
        char who[10];
        switch (fx.target) {
            case TRIG_TGT_SELF:        turns_seat_name(g, t.owner, who, sizeof(who)); break;
            case TRIG_TGT_EACH_OPP:    snprintf(who, sizeof(who), "EACH OPP"); break;
            case TRIG_TGT_ACTIVE:      snprintf(who, sizeof(who), "ACTIVE"); break;
            default:                   snprintf(who, sizeof(who), "EVERYONE"); break;
        }
        n += (size_t)snprintf(buf + n, len - n, "%s%s %+d%s", n ? ", " : "", who, (int)fx.amount,
                              fx.per_opp ? "/OPP" : "");
    }
    if (buf[0] == '\0') snprintf(buf, len, "NO EFFECT");
}

void turns_describe_report(const game_state_t &g, const turn_report_t &r, char *buf, size_t len) {
    size_t n = 0;
    buf[0] = '\0';
    for (uint8_t s = 0; s < TURN_MAX_SEATS && n < len; s++) {
        if (r.seat_delta[s] == 0) continue;
        char who[8];
        turns_seat_name(g, s, who, sizeof(who));
        n += (size_t)snprintf(buf + n, len - n, "%s%s %+d", n ? ", " : "", who, (int)r.seat_delta[s]);
    }
}
