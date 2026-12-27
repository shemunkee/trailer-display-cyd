#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "theme.h"

using namespace theme;

lv_obj_t* ui_card(lv_obj_t* parent, int x, int y, int w, int h) {
  lv_obj_t* c = lv_obj_create(parent);
  lv_obj_set_pos(c, x, y);
  lv_obj_set_size(c, w, h);
  lv_obj_set_style_bg_color(c, lv_color_hex(CARD), 0);
  lv_obj_set_style_radius(c, RADIUS, 0);
  lv_obj_set_style_border_width(c, 0, 0);
  lv_obj_set_style_pad_all(c, CARD_PAD, 0);
  lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  return c;
}

lv_obj_t* ui_text(lv_obj_t* parent, const char* s, const lv_font_t* font, uint32_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, s);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  return l;
}

lv_obj_t* ui_button(lv_obj_t* parent, const char* label, int x, int y, int w, int h) {
  lv_obj_t* b = lv_button_create(parent);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_bg_color(b, lv_color_hex(DIVIDER), 0);
  lv_obj_set_style_radius(b, 6, 0);
  lv_obj_set_style_shadow_width(b, 0, 0);
  lv_obj_set_ext_click_area(b, 4);
  lv_obj_t* l = ui_text(b, label, &lv_font_montserrat_12, TEXT);
  lv_obj_center(l);
  return b;
}

static bool dimmed = false;

void ui_set_dim(bool dim) { dimmed = dim; }
uint32_t ui_color(uint32_t c) { return dimmed ? MUTED : c; }

// Compared against a hash of the text we last set, kept in the label's user
// data: a "..." label (LV_LABEL_LONG_DOT) rewrites its own text when it doesn't
// fit, so comparing with lv_label_get_text() would reset it every tick
static uintptr_t textHash(const char* s) {
  uint32_t h = 2166136261u;  // FNV-1a
  while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
  return h | 1;  // never 0, which means "not set through here yet"
}

void ui_set_text(lv_obj_t* l, const char* s) {
  uintptr_t h = textHash(s);
  if ((uintptr_t)lv_obj_get_user_data(l) == h) return;
  lv_obj_set_user_data(l, (void*)h);
  if (strcmp(lv_label_get_text(l), s) != 0) lv_label_set_text(l, s);
}

void ui_set_color(lv_obj_t* l, uint32_t c) {
  lv_color_t col = lv_color_hex(ui_color(c));
  if (!lv_color_eq(lv_obj_get_style_text_color(l, 0), col)) lv_obj_set_style_text_color(l, col, 0);
}

void ui_fmt_watts(char* buf, size_t len, float w, bool sign) {
  if (isnan(w)) snprintf(buf, len, "--");
  else if (fabsf(w) < 999.5f) snprintf(buf, len, sign ? "%+.0f W" : "%.0f W", w);
  else snprintf(buf, len, sign ? "%+.1f kW" : "%.1f kW", w / 1000.0f);
}

lv_obj_t* ui_bar(lv_obj_t* parent, int radius, bool vertical) {
  lv_obj_t* bar = lv_obj_create(parent);
  lv_obj_remove_style_all(bar);
  lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_radius(bar, radius, 0);
  lv_obj_t* fill = lv_obj_create(bar);
  lv_obj_remove_style_all(fill);
  lv_obj_remove_flag(fill, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(fill, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(fill, lv_pct(vertical ? 100 : 0), lv_pct(vertical ? 0 : 100));
  lv_obj_align(fill, vertical ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_set_style_radius(fill, radius, 0);
  lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
  lv_obj_set_user_data(bar, (void*)(intptr_t)vertical);
  return bar;
}

void ui_bar_set(lv_obj_t* bar, int pct, uint32_t color) {
  lv_obj_t* fill = lv_obj_get_child(bar, 0);
  int32_t size = lv_pct(LV_CLAMP(0, pct, 100));
  if (lv_obj_get_user_data(bar)) {
    if (lv_obj_get_style_height(fill, 0) != size) lv_obj_set_height(fill, size);
  } else if (lv_obj_get_style_width(fill, 0) != size) lv_obj_set_width(fill, size);
  lv_color_t c = lv_color_hex(ui_color(color));
  if (!lv_color_eq(lv_obj_get_style_bg_color(fill, 0), c)) lv_obj_set_style_bg_color(fill, c, 0);
}

lv_obj_t* ui_rows(lv_obj_t* parent) {
  lv_obj_t* c = lv_obj_create(parent);
  lv_obj_remove_style_all(c);
  lv_obj_set_width(c, lv_pct(100));
  lv_obj_set_flex_grow(c, 1);
  lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
  lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  return c;
}

lv_obj_t* ui_row(lv_obj_t* column, const char* label, bool last) {
  lv_obj_t* r = lv_obj_create(column);
  lv_obj_remove_style_all(r);
  lv_obj_set_width(r, lv_pct(100));
  lv_obj_set_flex_grow(r, 1);
  lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  if (!last) {
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, 1, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(DIVIDER), 0);
  }
  lv_obj_t* l = ui_text(r, label, &lv_font_montserrat_12, MUTED);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_t* v = ui_text(r, "--", &lv_font_montserrat_14, TEXT);
  lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);
  return v;
}
