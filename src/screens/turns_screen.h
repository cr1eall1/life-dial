/**
 * turns_screen.h — turn tracker on the knob: table size, who goes first,
 * start / pass turn, undo, knocked-out opponents, and the way into the
 * triggers list. Long-pressing the life disc passes the turn without
 * coming here once turns have started.
 */

#pragma once

#include <lvgl.h>
#include "../turns.h"

/* With an animation, LVGL deletes the outgoing screen when the slide ends
 * (callers use their release()). LV_SCR_LOAD_ANIM_NONE loads it plainly,
 * for callers that delete their own screen (the menu's destroy()). */
void turns_screen_create(lv_scr_load_anim_t anim = LV_SCR_LOAD_ANIM_FADE_ON);
/* Tear down without deleting (the next screen's load animation deletes it). */
void turns_screen_release();

/* Linked dials (net/dial_link): redraw after the shared table changed;
 * `ev` is a turn passed (or undone, `undo`) on any dial. */
void turns_screen_link_update(const turn_report_t *ev, bool undo);
