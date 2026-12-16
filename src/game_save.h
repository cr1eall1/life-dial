/**
 * game_save.h — keeps the current game in flash so the dial picks up where
 * it left off after it's turned off or the battery dies: life, poison,
 * commander damage, turn number, whose turn it is, and the triggers.
 *
 * Saves a few seconds after the game stops changing (not on every knob
 * click), so flash isn't written constantly. The undo steps and the life
 * history graph aren't saved; after a restore the history starts with one
 * entry for the restored life total.
 */

#pragma once

/* Call once at boot, after app_state_reset_game(). Returns true if a saved
 * game was loaded into g_game / g_turns. */
bool game_save_restore();

/* Call from loop(). Cheap: checks once a second whether anything changed. */
void game_save_poll();

/* Write right away (skips the settle delay). */
void game_save_now();
