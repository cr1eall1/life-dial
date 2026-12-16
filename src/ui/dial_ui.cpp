#include "dial_ui.h"
#include "theme.h"

lv_obj_t *dial_screen_create(lv_event_cb_t gesture_cb, const char *title, lv_obj_t **title_out) {
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, theme_bg_bottom(), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    if (gesture_cb) lv_obj_add_event_cb(scr, gesture_cb, LV_EVENT_GESTURE, nullptr);

    lv_obj_t *ring = lv_obj_create(scr);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 352, 352);
    lv_obj_center(ring);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 6, 0);
    lv_obj_set_style_border_color(ring, theme_accent(), 0);
    lv_obj_set_style_border_opa(ring, LV_OPA_60, 0);
    lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *t = lv_label_create(scr);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, &font_bold_24, 0);
    lv_obj_set_style_text_letter_space(t, 3, 0);
    lv_obj_set_style_text_color(t, theme_accent(), 0);
    lv_obj_align(t, LV_ALIGN_CENTER, 0, -134);
    if (title_out) *title_out = t;
    return scr;
}

lv_obj_t *dial_list_create(lv_obj_t *screen) {
    lv_obj_t *list = lv_obj_create(screen);
    lv_obj_remove_style_all(list);
    lv_obj_set_size(list, DIAL_ROW_W + 8, DIAL_LIST_H);
    lv_obj_align(list, LV_ALIGN_CENTER, 0, -6);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(list, 6, 0);
    lv_obj_set_style_pad_ver(list, 4, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(list, LV_OBJ_FLAG_GESTURE_BUBBLE);
    return list;
}

lv_obj_t *dial_row_create(lv_obj_t *list, lv_coord_t h, lv_color_t accent,
                          lv_event_cb_t click, lv_event_cb_t hold, uint8_t idx) {
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, DIAL_ROW_W, h);
    lv_obj_set_style_radius(row, 22, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(row, THEME_PANEL, 0);
    lv_obj_set_style_border_color(row, accent, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_SCROLL_CHAIN);
    if (click) lv_obj_add_event_cb(row, click, LV_EVENT_SHORT_CLICKED, (void *)(uintptr_t)idx);
    if (hold) lv_obj_add_event_cb(row, hold, LV_EVENT_LONG_PRESSED, (void *)(uintptr_t)idx);
    return row;
}

lv_obj_t *dial_row_label(lv_obj_t *row, const char *text, const lv_font_t *font, lv_color_t color,
                         lv_align_t align, lv_coord_t x, lv_coord_t y) {
    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_align(l, align, x, y);
    return l;
}

void dial_row_style(lv_obj_t *row, bool selected, bool dim) {
    if (!row) return;
    lv_obj_set_style_border_width(row, selected ? 3 : 1, 0);
    lv_obj_set_style_border_opa(row, selected ? LV_OPA_COVER : LV_OPA_30, 0);
    lv_obj_set_style_bg_color(row, selected ? theme_bg_top() : THEME_PANEL, 0);
    lv_obj_set_style_opa(row, dim ? LV_OPA_50 : LV_OPA_COVER, 0);
}

lv_obj_t *dial_foot_create(lv_obj_t *screen) {
    lv_obj_t *l = lv_label_create(screen);
    lv_label_set_text(l, "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, 220);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(l, theme_healthy(), 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, 128);
    return l;
}

bool dial_was_swipe() {
    lv_indev_t *indev = lv_indev_get_act();
    return indev && lv_indev_get_gesture_dir(indev) != LV_DIR_NONE;
}
