#include "temps_screen.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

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

static lv_obj_t* column(lv_obj_t* page, const lv_font_t* font, uint32_t color, lv_align_t align, int x) {
  lv_obj_t* l = ui_text(page, "", font, color);
  int line = lv_font_get_line_height(font);
  lv_obj_set_style_text_line_space(l, ROW_H - line, 0);
  lv_obj_set_style_text_align(l, align == LV_ALIGN_TOP_LEFT ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(l, align, x, 1 + (ROW_H - line) / 2);
  return l;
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
  }
}

void temps_screen_update() {
  SwitchbotStatus s = switchbot_status();
  char n[SWITCHBOT_MAX * (SWITCHBOT_NAME_MAX + 8)] = "", t[SWITCHBOT_MAX * 14] = "", h[SWITCHBOT_MAX * 8] = "", b[16];
  for (int i = 0; i < s.count; i++) {
    const SwitchbotSensor& r = s.sensors[i];
    if (i) {
      strlcat(n, "\n", sizeof(n));
      strlcat(t, "\n", sizeof(t));
      strlcat(h, "\n", sizeof(h));
    }
    strlcat(n, r.name, sizeof(n));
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
