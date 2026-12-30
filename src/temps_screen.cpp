#include "temps_screen.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <utility>

#include "board.h"
#include "mqtt_link.h"
#include "switchbot.h"
#include "theme.h"
#include "ui.h"

using namespace theme;

static constexpr int ROW_H = 35;
static constexpr int BATTERY_LOW = 20;  // percent
static constexpr uint32_t OLD_MS = 5 * 60000;

// One label per column, a line per sensor: LVGL's memory is nearly full, and
// a label per value would take four times as much
static lv_obj_t *names, *temps, *humidities;

// The chooser borrows those labels: names, and each one's place in the order
static lv_obj_t* bar = nullptr;  // its buttons, over the bottom bar; set while choosing
static lv_obj_t* moreButton;
static std::unique_ptr<SwitchbotDevice[]> choices;
static int choiceCount, firstShown, pickCount;
static int8_t picks[SWITCHBOT_MAX];  // indexes into choices, in order
static bool full;                    // tapped a sixth one
static constexpr int ARROW_X = 248;  // taps from here to the right edge are on the arrow

// Lines ROW_H apart, whatever the font
static void setFont(lv_obj_t* l, const lv_font_t* font) {
  int line = lv_font_get_line_height(font);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_line_space(l, ROW_H - line, 0);
  lv_obj_set_y(l, 1 + (ROW_H - line) / 2);
}

static lv_obj_t* column(lv_obj_t* page, const lv_font_t* font, uint32_t color, lv_align_t align, int x) {
  lv_obj_t* l = ui_text(page, "", font, color);
  lv_obj_set_style_text_align(l, align == LV_ALIGN_TOP_LEFT ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(l, align, x, 0);
  setFont(l, font);
  return l;
}

static int placeOf(int choice) {  // 0 = first, pickCount = not chosen
  int p = 0;
  while (p < pickCount && picks[p] != choice) p++;
  return p;
}

static void showChoices() {
  char n[SWITCHBOT_MAX * (SWITCHBOT_NAME_MAX + 1)] = "", t[SWITCHBOT_MAX * 3] = "", up[SWITCHBOT_MAX * 5] = "";
  for (int i = firstShown; i < choiceCount && i < firstShown + SWITCHBOT_MAX; i++) {
    if (i > firstShown) {
      strlcat(n, "\n", sizeof(n));
      strlcat(t, "\n", sizeof(t));
      strlcat(up, "\n", sizeof(up));
    }
    strlcat(n, choices[i].name, sizeof(n));
    int p = placeOf(i);
    char place[2] = "+";
    if (p < pickCount) place[0] = '1' + p;
    strlcat(t, place, sizeof(t));
    strlcat(up, p > 0 && p < pickCount ? LV_SYMBOL_UP : " ", sizeof(up));  // the first can't go higher
  }
  ui_set_text(names, n);
  ui_set_text(temps, t);
  ui_set_text(humidities, up);
  ui_set_color(temps, AC);
  if (choiceCount > SWITCHBOT_MAX) lv_obj_remove_flag(moreButton, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(moreButton, LV_OBJ_FLAG_HIDDEN);
}

// Those shown now come first, in their order, then the rest of the account
static void loadChoices() {
  std::unique_ptr<SwitchbotDevice[]> all(new SwitchbotDevice[SWITCHBOT_LIST_MAX]);
  int count = switchbot_list(all.get(), SWITCHBOT_LIST_MAX);
  if (!count) return;  // not known yet; asked again at the next update
  choices.reset(new SwitchbotDevice[SWITCHBOT_LIST_MAX]);
  choiceCount = pickCount = 0;
  SwitchbotStatus s = switchbot_status();
  auto shown = [&](const SwitchbotDevice& d) {
    for (int i = 0; i < s.count; i++)
      if (!strcmp(s.sensors[i].device.id, d.id)) return true;
    return false;
  };
  for (int i = 0; i < s.count; i++) {
    picks[pickCount++] = choiceCount;
    choices[choiceCount++] = s.sensors[i].device;
  }
  for (int i = 0; i < count && choiceCount < SWITCHBOT_LIST_MAX; i++)
    if (!shown(all[i])) choices[choiceCount++] = all[i];
}

static void onRow(lv_event_t*) {
  if (!bar || !choices) return;
  lv_point_t at;
  lv_indev_get_point(lv_indev_active(), &at);
  int row = (at.y - PAD) / ROW_H;
  int i = firstShown + row;
  if (at.y < PAD || row >= SWITCHBOT_MAX || i >= choiceCount) return;
  int place = placeOf(i);
  if (at.x >= ARROW_X && place < pickCount) {
    // Up one: swaps lines with the one before it, so the numbers stay put and the names move
    full = false;
    if (place > 0) std::swap(choices[i], choices[picks[place - 1]]);
    return showChoices();
  }
  full = place == SWITCHBOT_MAX;
  if (place < pickCount) {  // tapped again: out, and the ones after it move up
    pickCount--;
    for (; place < pickCount; place++) picks[place] = picks[place + 1];
  } else if (!full) {
    picks[pickCount++] = i;
  }
  showChoices();
}

enum BarAction { BTN_CANCEL, BTN_CLEAR, BTN_MORE, BTN_DONE };

static void onBar(lv_event_t* e) {
  intptr_t action = (intptr_t)lv_event_get_user_data(e);
  full = false;
  if (action == BTN_CLEAR) pickCount = 0;
  if (action == BTN_MORE) firstShown = firstShown + SWITCHBOT_MAX < choiceCount ? firstShown + SWITCHBOT_MAX : 0;
  if (action == BTN_CLEAR || action == BTN_MORE) {
    if (choices) showChoices();
    return;
  }
  if (action == BTN_DONE && choices) {
    SwitchbotDevice d[SWITCHBOT_MAX];
    for (int i = 0; i < pickCount; i++) d[i] = choices[picks[i]];
    switchbot_choose(d, pickCount);
    mqtt_link_nudge();
  }
  temps_screen_close_chooser();
}

void temps_screen_choose() {
  if (bar) return;
  firstShown = 0;
  full = false;
  bar = lv_obj_create(lv_screen_active());
  lv_obj_remove_style_all(bar);
  lv_obj_set_pos(bar, 0, SCREEN_H - NAV_H);
  lv_obj_set_size(bar, SCREEN_W, NAV_H);
  lv_obj_set_style_bg_color(bar, lv_color_hex(BG), 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
  static const char* const LABELS[] = {"Cancel", "Clear", "More", "Done"};
  for (int i = 0; i < 4; i++) {
    lv_obj_t* b = ui_button(bar, LABELS[i], PAD + i * 76, 5, 68, 30);
    lv_obj_add_event_cb(b, onBar, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    if (i == BTN_MORE) moreButton = b;
    if (i == BTN_DONE) {
      lv_obj_set_style_bg_color(b, lv_color_hex(AC), 0);
      lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(BG), 0);
    }
  }
  ui_set_text(names, "");
  ui_set_text(temps, "");
  ui_set_text(humidities, "");
  setFont(humidities, &lv_font_montserrat_18);  // the arrows
  ui_set_color(humidities, TEXT);
  temps_screen_update();
}

void temps_screen_close_chooser() {
  if (!bar) return;
  lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
  lv_obj_delete_async(bar);  // this can be a tap on one of its buttons
  bar = nullptr;
  choices.reset();
  setFont(humidities, &lv_font_montserrat_12);
  ui_set_color(humidities, MUTED);
  temps_screen_update();
}

const char* temps_screen_hint() {
  if (!bar || !choices) return nullptr;
  if (full) return "5 is the most. Tap one to take it out";
  return pickCount ? "Tap in the order you want, up to 5" : "None chosen: shows the first 5";
}

void temps_screen_create(lv_obj_t* page) {
  names = column(page, &lv_font_montserrat_14, TEXT, LV_ALIGN_TOP_LEFT, 0);
  temps = column(page, &lv_font_montserrat_18, TEXT, LV_ALIGN_TOP_RIGHT, -52);
  humidities = column(page, &lv_font_montserrat_12, MUTED, LV_ALIGN_TOP_RIGHT, 0);
  for (int i = 1; i < SWITCHBOT_MAX; i++) {
    lv_obj_t* line = lv_obj_create(page);
    lv_obj_remove_style_all(line);
    lv_obj_set_pos(line, 0, i * ROW_H);
    lv_obj_set_size(line, 296, 1);
    lv_obj_set_style_bg_color(line, lv_color_hex(DIVIDER), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    lv_obj_remove_flag(line, LV_OBJ_FLAG_CLICKABLE);
  }
  lv_obj_add_event_cb(page, onRow, LV_EVENT_CLICKED, nullptr);
}

void temps_screen_update() {
  if (bar) {
    if (choices) return;
    loadChoices();
    if (choices) showChoices();
    return;
  }
  SwitchbotStatus s = switchbot_status();
  char n[SWITCHBOT_MAX * (SWITCHBOT_NAME_MAX + 8)] = "", t[SWITCHBOT_MAX * 14] = "", h[SWITCHBOT_MAX * 8] = "", b[16];
  for (int i = 0; i < s.count; i++) {
    const SwitchbotSensor& r = s.sensors[i];
    if (i) {
      strlcat(n, "\n", sizeof(n));
      strlcat(t, "\n", sizeof(t));
      strlcat(h, "\n", sizeof(h));
    }
    strlcat(n, r.device.name, sizeof(n));
    if (r.battery >= 0 && r.battery <= BATTERY_LOW) strlcat(n, "  " LV_SYMBOL_BATTERY_EMPTY, sizeof(n));
    if (isnan(r.tempC)) strlcat(t, "--", sizeof(t));
    else {
      snprintf(b, sizeof(b), "%.1f\xC2\xB0" "F", r.tempC * 9 / 5 + 32);
      strlcat(t, b, sizeof(t));
    }
    if (isnan(r.humidity)) strlcat(h, " ", sizeof(h));  // keeps its line
    else {
      snprintf(b, sizeof(b), "%.0f%%", r.humidity);
      strlcat(h, b, sizeof(h));
    }
  }
  ui_set_text(names, n);
  ui_set_text(temps, t);
  ui_set_text(humidities, h);
  ui_set_dim(!s.readMs || millis() - s.readMs > OLD_MS);
  ui_set_color(temps, TEXT);
  ui_set_dim(false);
}

const char* temps_screen_problem() {
  switch (switchbot_status().problem) {
    case SwitchbotProblem::NoWifi: return "NO WIFI";
    case SwitchbotProblem::Refused: return "SWITCHBOT KEY REFUSED";
    case SwitchbotProblem::NoAnswer: return "SWITCHBOT NOT ANSWERING";
    case SwitchbotProblem::NoSensors: return "NO SENSORS FOUND";
    default: return nullptr;
  }
}

uint32_t temps_screen_read_ms() { return switchbot_status().readMs; }
