#include "game_save.h"
#include "app_state.h"
#include "turns.h"
#include "life_history.h"
#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

#define SAVE_NAMESPACE  "dialgame"
#define SAVE_KEY        "game"
#define SAVE_MAGIC      0x4C444731UL   /* "LDG1" */
#define SAVE_VERSION    1              /* bump when saved_game_t changes shape */
#define SAVE_CHECK_MS   1000
#define SAVE_SETTLE_MS  2500           /* unchanged this long before writing */

/* Only ever read back by this same firmware build, so the raw structs are
 * fine; `size` and `version` catch a firmware update that changed them. */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint8_t player_count;
    uint8_t selected_player;
    int16_t starting_life;
    int16_t storm_count;
    player_state_t players[MAX_PLAYERS];
    turn_state_t turns;
} saved_game_t;

static uint32_t s_saved_hash = 0;
static bool s_have_saved = false;
static uint32_t s_pending_hash = 0;
static bool s_pending = false;
static uint32_t s_pending_since = 0;
static uint32_t s_last_check = 0;

static void capture(saved_game_t &s) {
    memset(&s, 0, sizeof(s));
    s.magic = SAVE_MAGIC;
    s.version = SAVE_VERSION;
    s.size = sizeof(saved_game_t);
    s.player_count = g_game.player_count;
    s.selected_player = g_game.selected_player;
    s.starting_life = g_game.starting_life;
    s.storm_count = g_game.storm_count;
    memcpy(s.players, g_game.players, sizeof(s.players));
    memcpy(&s.turns, &g_turns, sizeof(s.turns));
}

/* FNV-1a: enough to notice that something changed. */
static uint32_t hash_of(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint32_t h = 2166136261UL;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619UL;
    }
    return h;
}

static void write_save(const saved_game_t &s, uint32_t h) {
    Preferences prefs;
    if (!prefs.begin(SAVE_NAMESPACE, false)) return;
    size_t n = prefs.putBytes(SAVE_KEY, &s, sizeof(s));
    prefs.end();
    if (n == sizeof(s)) {
        s_saved_hash = h;
        s_have_saved = true;
        s_pending = false;
        Serial.printf("[save] game saved (turn %u, life %d)\n", (unsigned)s.turns.number, s.players[0].life);
    }
}

bool game_save_restore() {
    Preferences prefs;
    if (!prefs.begin(SAVE_NAMESPACE, true)) return false;   /* first boot: nothing saved yet */
    saved_game_t s;
    bool ok = prefs.getBytesLength(SAVE_KEY) == sizeof(s) &&
              prefs.getBytes(SAVE_KEY, &s, sizeof(s)) == sizeof(s);
    prefs.end();
    ok = ok && s.magic == SAVE_MAGIC && s.version == SAVE_VERSION && s.size == sizeof(saved_game_t) &&
         s.player_count >= 1 && s.player_count <= MAX_PLAYERS;
    if (!ok) return false;

    g_game.player_count = s.player_count;
    g_game.selected_player = s.selected_player < s.player_count ? s.selected_player : 0;
    g_game.starting_life = s.starting_life;
    g_game.storm_count = s.storm_count;
    memcpy(g_game.players, s.players, sizeof(g_game.players));
    memcpy(&g_turns, &s.turns, sizeof(g_turns));
    turns_clear_undo();

    life_history_clear(g_game.starting_life);
    int16_t diff = g_game.players[0].life - g_game.starting_life;
    if (diff != 0) life_history_push(diff, g_game.players[0].life);

    s_saved_hash = hash_of(&s, sizeof(s));
    s_have_saved = true;
    Serial.printf("[save] restored game: turn %u, life %d, %u trigger(s)\n",
                  (unsigned)g_turns.number, g_game.players[0].life, (unsigned)turns_trigger_count());
    return true;
}

void game_save_poll() {
    uint32_t now = millis();
    if (now - s_last_check < SAVE_CHECK_MS) return;
    s_last_check = now;

    saved_game_t s;
    capture(s);
    uint32_t h = hash_of(&s, sizeof(s));
    if (s_have_saved && h == s_saved_hash) {
        s_pending = false;
        return;
    }
    if (!s_pending || h != s_pending_hash) {
        s_pending = true;
        s_pending_hash = h;
        s_pending_since = now;
        return;
    }
    if (now - s_pending_since >= SAVE_SETTLE_MS) write_save(s, h);
}

void game_save_now() {
    saved_game_t s;
    capture(s);
    write_save(s, hash_of(&s, sizeof(s)));
}
