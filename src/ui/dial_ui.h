/**
 * dial_ui.h — shared building blocks for the knob's list screens (turns,
 * triggers): the accent ring, a title, a scrolling column of pill rows
 * and a footer line. Same look as the counters screen.
 */

#pragma once

#include <lvgl.h>

#define DIAL_ROW_W   250
#define DIAL_ROW_H   44
#define DIAL_ROW_H2  54     /* two-line rows */
#define DIAL_LIST_H  220

/* New screen (not loaded yet) with the accent ring and a title label near
 * the top. `gesture_cb` gets the screen's LV_EVENT_GESTURE. */
lv_obj_t *dial_screen_create(lv_event_cb_t gesture_cb, const char *title, lv_obj_t **title_out);

/* Scrolling column for rows, centered on the screen. */
lv_obj_t *dial_list_create(lv_obj_t *screen);

/* One pill row. `click` gets LV_EVENT_SHORT_CLICKED and `hold` gets
 * LV_EVENT_LONG_PRESSED (either may be null); both get `idx` as user data. */
lv_obj_t *dial_row_create(lv_obj_t *list, lv_coord_t h, lv_color_t accent,
                          lv_event_cb_t click, lv_event_cb_t hold, uint8_t idx);

/* A label inside a row. */
lv_obj_t *dial_row_label(lv_obj_t *row, const char *text, const lv_font_t *font, lv_color_t color,
                         lv_align_t align, lv_coord_t x, lv_coord_t y);

/* Selected rows get a thick border and a lighter fill; dim rows fade out. */
void dial_row_style(lv_obj_t *row, bool selected, bool dim);

/* Wrapped, centered label under the list for status and results. */
lv_obj_t *dial_foot_create(lv_obj_t *screen);

/* True while the touch that's ending was a swipe (its release also
 * arrives as a click). */
bool dial_was_swipe();
