/**
 * triggers_screen.h — the game's per-turn life triggers on the knob: a
 * list (tap to edit, hold to switch on/off) and an editor that starts
 * from a preset (PRESET row) and lets the knob change each part.
 * Swiping goes back to the turns screen; double-tap goes home.
 */

#pragma once

#include <lvgl.h>

void triggers_screen_create();
/* Tear down without deleting (the next screen's load animation deletes it). */
void triggers_screen_release();

/* Linked dials (net/dial_link): the shared triggers changed. */
void triggers_screen_link_update();
