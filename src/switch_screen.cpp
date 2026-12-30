#include "switch_screen.h"

#include <Arduino.h>
#include <string.h>

#include <new>

#include "mqtt_link.h"
#include "shelly.h"
#include "theme.h"
#include "ui.h"

using namespace theme;

static constexpr int ROW_H = 35;
static constexpr int PILL_W = 46, PILL_H = 24;
static constexpr int WIDTH = 296;
static constexpr int ROWS = 5;  // with more switches than that, the last one is More

// A label per column and the buttons drawn by hand: LVGL's memory is nearly full, and
// objects for every row would take too much
static lv_obj_t *page, *names, *watts;
static ShellyStatus* seen = nullptr;  // what's drawn; made when the page first opens, as fixed memory is full
static int first = 0;                 // the one on the top row

static int perPage() { return seen->count > ROWS ? ROWS - 1 : ROWS; }

static lv_obj_t* column(const lv_font_t* font, uint32_t color, lv_align_t align, int x) {
  lv_obj_t* l = ui_text(page, "", font, color);
  int line = lv_font_get_line_height(font);
  lv_obj_set_style_text_align(l, align == LV_ALIGN_TOP_LEFT ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_style_text_line_space(l, ROW_H - line, 0);
  lv_obj_align(l, align, x, 1 + (ROW_H - line) / 2);
  return l;
}

static void drawRow(lv_layer_t* layer, int x, int y, const char* text, bool on, bool usable) {
  lv_draw_rect_dsc_t r;
  lv_draw_rect_dsc_init(&r);
  r.bg_color = lv_color_hex(on ? CHARGE : CARD);
  r.radius = 6;
  int top = y + 1 + (ROW_H - PILL_H) / 2;
  lv_area_t pill = {x + WIDTH - PILL_W, top, x + WIDTH - 1, top + PILL_H - 1};
  if (usable) lv_draw_rect(layer, &r, &pill);
  lv_draw_label_dsc_t t;
  lv_draw_label_dsc_init(&t);
  t.font = &lv_font_montserrat_12;
  t.color = lv_color_hex(on ? BG : usable ? TEXT : MUTED);
  t.align = LV_TEXT_ALIGN_CENTER;
  t.text = text;
  int h = lv_font_get_line_height(t.font);
  pill.y1 = top + (PILL_H - h) / 2;
  pill.y2 = pill.y1 + h;
  lv_draw_label(layer, &t, &pill);
}

static void onDraw(lv_event_t* e) {
  if (!seen) return;
  lv_layer_t* layer = lv_event_get_layer(e);
  lv_area_t c;
  lv_obj_get_coords(page, &c);
  int x = c.x1 + PAD, y = c.y1 + PAD, rows = min(seen->count - first, perPage());
  for (int i = 0; i < rows; i++) {
    const ShellySwitch& s = seen->switches[first + i];
    bool on = s.state == ShellyState::On, off = s.state == ShellyState::Off;
    drawRow(layer, x, y + i * ROW_H, s.busy ? "..." : on ? "On" : off ? "Off" : "--", on && !s.busy, on || off);
  }
  if (seen->count > ROWS) drawRow(layer, x, y + (ROWS - 1) * ROW_H, "More", false, true);
  lv_draw_rect_dsc_t r;
  lv_draw_rect_dsc_init(&r);
  r.bg_color = lv_color_hex(DIVIDER);
  for (int i = 1; i < (seen->count > ROWS ? ROWS : rows); i++) {
    lv_area_t line = {x, y + i * ROW_H, x + WIDTH - 1, y + i * ROW_H};
    lv_draw_rect(layer, &r, &line);
  }
}

static int touchedRow() {
  lv_point_t at;
  lv_indev_get_point(lv_indev_active(), &at);
  return at.y < PAD ? -1 : (at.y - PAD) / ROW_H;
}

static int pressedRow = -1;

static void onPress(lv_event_t*) { pressedRow = touchedRow(); }

static void onTap(lv_event_t*) {
  int row = touchedRow();
  if (!seen || row < 0 || row >= ROWS || row != pressedRow) return;  // a finger that slid to another row switches nothing
  if (seen->count > ROWS && row == ROWS - 1) {
    first = first + perPage() < seen->count ? first + perPage() : 0;
    switch_screen_update();
    lv_obj_invalidate(page);
    return;
  }
  if (first + row >= seen->count) return;
  const ShellySwitch& s = seen->switches[first + row];
  if (s.busy || (s.state != ShellyState::On && s.state != ShellyState::Off)) return;
  shelly_set(s.id, s.state == ShellyState::Off);
  mqtt_link_nudge();
  switch_screen_update();
}

void switch_screen_create(lv_obj_t* p) {
  page = p;
  names = column(&lv_font_montserrat_14, TEXT, LV_ALIGN_TOP_LEFT, 0);
  watts = column(&lv_font_montserrat_12, MUTED, LV_ALIGN_TOP_RIGHT, -(PILL_W + 10));
  lv_obj_add_event_cb(page, onDraw, LV_EVENT_DRAW_MAIN_END, nullptr);
  lv_obj_add_event_cb(page, onPress, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(page, onTap, LV_EVENT_CLICKED, nullptr);
}

void switch_screen_update() {
  if (!seen) seen = new (std::nothrow) ShellyStatus;
  if (!seen) return;
  ShellyStatus& now = *seen;
  ShellyStatus s = shelly_status();
  bool redraw = s.count != now.count;
  for (int i = 0; i < s.count && !redraw; i++)
    redraw = s.switches[i].id != now.switches[i].id || s.switches[i].state != now.switches[i].state ||
             s.switches[i].busy != now.switches[i].busy;
  now = s;
  if (first >= s.count) first = 0;
  int last = min(first + perPage(), s.count);
  char n[ROWS * (SHELLY_NAME_MAX + 1)] = "", w[ROWS * 14] = "", b[14];
  for (int i = first; i < last; i++) {
    const ShellySwitch& r = s.switches[i];
    if (i > first) {
      strlcat(n, "\n", sizeof(n));
      strlcat(w, "\n", sizeof(w));
    }
    strlcat(n, r.name, sizeof(n));
    if (r.fault) strlcpy(b, "Overload", sizeof(b));
    else if (r.state == ShellyState::Locked) strlcpy(b, "Password", sizeof(b));
    else if (r.state == ShellyState::Offline) strlcpy(b, "No answer", sizeof(b));
    else if (isnan(r.watts)) strlcpy(b, " ", sizeof(b));  // keeps its line
    else ui_fmt_watts(b, sizeof(b), r.watts);
    strlcat(w, b, sizeof(w));
  }
  if (s.count > ROWS) {  // on the last row, whatever is above it
    for (int i = last - first; i < ROWS; i++) strlcat(n, "\n", sizeof(n));
    snprintf(b, sizeof(b), "%d-%d of %d", first + 1, last, s.count);
    strlcat(n, b, sizeof(n));
  }
  ui_set_text(names, n);
  ui_set_text(watts, w);
  if (redraw) lv_obj_invalidate(page);
}

const char* switch_screen_problem() { return seen && seen->searched && !seen->count ? "NO SHELLY FOUND ON WIFI" : nullptr; }

uint32_t switch_screen_read_ms() { return seen ? seen->readMs : 0; }
