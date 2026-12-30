#include "nav.h"

#include <Arduino.h>
#include <string.h>

#include "ac_screen.h"
#include "alarms_screen.h"
#include "battery_screen.h"
#include "board.h"
#include "mqtt_link.h"
#include "nav_icons.h"
#include "overview_screen.h"
#include "settings.h"
#include "settings_screen.h"
#include "shelly.h"
#include "snooze.h"
#include "solar_screen.h"
#include "switch_screen.h"
#include "switchbot.h"
#include "tanks_screen.h"
#include "temps_screen.h"
#include "theme.h"
#include "ui.h"
#include "update_ui.h"
#include "victron_data.h"

using namespace theme;

static constexpr uint32_t UPDATE_MS = 500;
static constexpr int PAGE_COUNT = (int)Page::Count;

struct NavButton {
  lv_obj_t* btn;
  lv_obj_t* icon;
  lv_obj_t* bar;  // blue bar on top of the active button
};

static lv_obj_t* pages[PAGE_COUNT];
static NavButton buttons[PAGE_COUNT];
static lv_obj_t* alarmDot;
static lv_obj_t* dataStatus;  // where the data comes from and how old it is, top right on data screens
static lv_image_dsc_t iconDsc[PAGE_COUNT];
static Page current = Page::Overview;
static lv_timer_t* updateTimer;

static const uint8_t* const ICON_DATA[PAGE_COUNT] = {
    nav_icon_home, nav_icon_battery, nav_icon_solar, nav_icon_ac, nav_icon_switches, nav_icon_tanks, nav_icon_temps, nav_icon_alarms, nav_icon_settings,
};
static bool alarmCheckDue = false;  // woke up: show Alarms once live data says there is one
static bool jumpedToAlarms = false;  // Alarms opened by itself, and nobody has tapped the bar since
static Page beforeAlarms = Page::Overview;
static uint32_t alarmSerialSeen = 0;  // newest device alarm we've already jumped to

// Every screen but Settings shows data, so greys out when it's stale (SPEC 5.6)
static bool isDataPage(Page p) { return p != Page::Settings; }

static void showDataStatus() {
  if (isDataPage(current)) lv_obj_remove_flag(dataStatus, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(dataStatus, LV_OBJ_FLAG_HIDDEN);
}

void nav_show(Page p) {
  temps_screen_close_chooser();
  current = p;
  showDataStatus();
  switchbot_show(p == Page::Temps);
  shelly_show(p == Page::Switches);
  if (p == Page::Temps || p == Page::Switches) mqtt_link_nudge();
  for (int i = 0; i < PAGE_COUNT; i++) {
    if (i == (int)p) lv_obj_remove_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
  }
  for (int i = 0; i < PAGE_COUNT; i++) {
    if (!buttons[i].btn) continue;
    bool on = i == (int)p;
    lv_obj_set_style_bg_opa(buttons[i].btn, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_image_recolor(buttons[i].icon, lv_color_hex(on ? TEXT : MUTED), 0);
    if (on) lv_obj_remove_flag(buttons[i].bar, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(buttons[i].bar, LV_OBJ_FLAG_HIDDEN);
  }
}

void nav_refresh() {
  if (updateTimer) lv_timer_ready(updateTimer);
}

static void jumpToAlarms() {
  if (current == Page::Alarms) return;
  beforeAlarms = current;
  jumpedToAlarms = true;
  nav_show(Page::Alarms);
}

// After waking (SPEC 6.10): Alarms if a device alarm is active, otherwise the page that was
// open. If that was Alarms only because it opened by itself, the page before it.
static void showPageAfterWaking(const VictronData& d) {
  bool active = false;
  for (const AlarmEntry& a : d.alarms) active |= a.used;
  if (active) {
    snooze_wake();  // an alarm goes before the photo
    jumpToAlarms();
  }
  if (!active && jumpedToAlarms && current == Page::Alarms) nav_show(beforeAlarms);
  if (!active) jumpedToAlarms = false;
}

void nav_woke() {
  switchbot_show(current == Page::Temps);
  shelly_show(current == Page::Switches);
  alarmCheckDue = true;
  nav_refresh();  // nothing was drawn while asleep: grey the old values straight away
}

static void onNav(lv_event_t* e) {
  jumpedToAlarms = false;
  nav_show((Page)(intptr_t)lv_event_get_user_data(e));
}

static lv_obj_t* makePage(lv_obj_t* scr) {
  lv_obj_t* p = lv_obj_create(scr);
  lv_obj_remove_style_all(p);
  lv_obj_set_pos(p, 0, 0);
  lv_obj_set_size(p, SCREEN_W, SCREEN_H - NAV_H);
  lv_obj_set_style_pad_all(p, PAD, 0);
  lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
  return p;
}

static void buildBar(lv_obj_t* scr) {
  lv_obj_t* bar = lv_obj_create(scr);
  lv_obj_remove_style_all(bar);
  lv_obj_set_pos(bar, 0, SCREEN_H - NAV_H);
  lv_obj_set_size(bar, SCREEN_W, NAV_H);
  lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(bar, 1, 0);
  lv_obj_set_style_border_color(bar, lv_color_hex(DIVIDER), 0);
  lv_obj_set_style_pad_hor(bar, PAD, 0);
  lv_obj_set_style_pad_ver(bar, 4, 0);
  lv_obj_set_style_pad_column(bar, 3, 0);  // as in the mockup; eight buttons of 34px, nine of 30
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

  for (int i = 0; i < PAGE_COUNT; i++) {
    if (i == (int)Page::Temps && !switchbot_configured()) continue;
    NavButton& b = buttons[i];
    b.btn = lv_obj_create(bar);
    lv_obj_remove_style_all(b.btn);
    lv_obj_set_flex_grow(b.btn, 1);
    lv_obj_set_height(b.btn, 32);
    lv_obj_set_style_radius(b.btn, 6, 0);
    lv_obj_set_style_bg_color(b.btn, lv_color_hex(CARD), 0);
    lv_obj_add_flag(b.btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(b.btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(b.btn, onNav, LV_EVENT_CLICKED, (void*)(intptr_t)i);

    iconDsc[i].header.magic = LV_IMAGE_HEADER_MAGIC;
    iconDsc[i].header.cf = LV_COLOR_FORMAT_A8;
    iconDsc[i].header.w = NAV_ICON_SIZE;
    iconDsc[i].header.h = NAV_ICON_SIZE;
    iconDsc[i].header.stride = NAV_ICON_SIZE;
    iconDsc[i].data_size = NAV_ICON_SIZE * NAV_ICON_SIZE;
    iconDsc[i].data = ICON_DATA[i];
    b.icon = lv_image_create(b.btn);
    lv_image_set_src(b.icon, &iconDsc[i]);
    lv_obj_set_style_image_recolor_opa(b.icon, LV_OPA_COVER, 0);
    lv_obj_center(b.icon);

    b.bar = lv_obj_create(b.btn);
    lv_obj_remove_style_all(b.bar);
    lv_obj_remove_flag(b.bar, LV_OBJ_FLAG_CLICKABLE);  // taps go to the button
    lv_obj_set_size(b.bar, 20, 2);  // mockup: 10px in from each side of a ~40px button
    lv_obj_set_style_radius(b.bar, 1, 0);
    lv_obj_set_style_bg_opa(b.bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b.bar, lv_color_hex(AC), 0);
    lv_obj_align(b.bar, LV_ALIGN_TOP_MID, 0, 0);
  }

  alarmDot = lv_obj_create(buttons[(int)Page::Alarms].btn);
  lv_obj_remove_style_all(alarmDot);
  lv_obj_remove_flag(alarmDot, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_size(alarmDot, 7, 7);
  lv_obj_set_style_radius(alarmDot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(alarmDot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(alarmDot, lv_color_hex(ALARM), 0);
  lv_obj_align(alarmDot, LV_ALIGN_TOP_RIGHT, -9, 5);  // mockup: top 5, right 9
  lv_obj_add_flag(alarmDot, LV_OBJ_FLAG_HIDDEN);
}

// "just now", "15s ago", "12m ago", "2h 05m ago", "3d 4h ago"
static void fmtAgo(char* buf, size_t len, uint32_t ms) {
  uint32_t sec = (millis() - ms) / 1000, mins = sec / 60;
  if (sec < 10) snprintf(buf, len, "just now");
  else if (mins < 1) snprintf(buf, len, "%lus ago", (unsigned long)sec);
  else if (mins < 60) snprintf(buf, len, "%lum ago", (unsigned long)mins);
  else if (mins < 24 * 60) snprintf(buf, len, "%luh %02lum ago", (unsigned long)(mins / 60), (unsigned long)(mins % 60));
  else snprintf(buf, len, "%lud %luh ago", (unsigned long)(mins / 1440), (unsigned long)(mins % 1440 / 60));
}

// Whole-system freshness (SPEC 5.6): the Cerbo only sends a value when it
// changes, so a steady group (shore at 0 W, Quattro state) goes quiet while
// still correct. Data counts as live once the Cerbo has answered in full and while
// anything at all arrived in the last 30 s; battery voltage and current change
// every second or two. Returns nullptr when live, otherwise what's wrong.
static const char* problem(const LinkStatus& ls) {
  switch (ls.state) {
    case LinkState::Live: return ls.silent ? "TRAILER OFFLINE" : nullptr;
    case LinkState::Loading:
      if (!ls.silent) return "CONNECTING";
      return ls.mode == LinkMode::Cloud ? "TRAILER OFFLINE" : "NO DATA FROM CERBO";
    default: break;
  }
  if (mqtt_link_waking()) return "CONNECTING";
  switch (ls.state) {
    case LinkState::NoNetwork:
    case LinkState::NetworkMissing:
    case LinkState::JoinFailed: return "NO WIFI";
    default: return "NO CONNECTION";
  }
}

// Updates the line at the top right; true if the values below it are live
static bool updateDataStatus(const LinkStatus& ls) {
  const char* what = problem(ls);
  bool live = !what;
  char ago[24] = "no data yet", text[56];
  uint32_t dataMs = ls.lastDataMs;
  const char* source = ls.mode == LinkMode::Cloud ? "VRM" : "CERBO";
  if (current == Page::Temps) {  // its values come from SwitchBot
    what = temps_screen_problem();
    dataMs = temps_screen_read_ms();
    source = "SWITCHBOT";
  }
  if (current == Page::Switches) {  // straight from the Shellys, whether or not the Cerbo answers
    bool noWifi = ls.state == LinkState::NoNetwork || ls.state == LinkState::NetworkMissing || ls.state == LinkState::JoinFailed;
    what = noWifi ? "NO WIFI" : switch_screen_problem();
    dataMs = switch_screen_read_ms();
    source = "SHELLY";
  }
  if (dataMs) fmtAgo(ago, sizeof(ago), dataMs);
  if (what && !dataMs && current == Page::Switches) strlcpy(text, what, sizeof(text));
  else if (what) snprintf(text, sizeof(text), "%s " LV_SYMBOL_BULLET " %s", what, ago);
  else if (!dataMs && current == Page::Temps) snprintf(text, sizeof(text), "%s " LV_SYMBOL_BULLET " Asking...", source);
  else if (!dataMs && current == Page::Switches) snprintf(text, sizeof(text), "%s " LV_SYMBOL_BULLET " Looking...", source);
  else snprintf(text, sizeof(text), "%s " LV_SYMBOL_BULLET " Updated %s", source, ago);
  if (current == Page::Temps && temps_screen_hint()) {
    strlcpy(text, temps_screen_hint(), sizeof(text));
    what = nullptr;
  }
  ui_set_text(dataStatus, text);
  ui_set_color(dataStatus, what ? WARN : MUTED);
  return live;
}

static void onUpdate(lv_timer_t*) {
  if (snooze_asleep()) {  // nothing to show; only an install in the dark needs following
    update_ui_tick(false);
    return;
  }
  bool waking = mqtt_link_waking();
  LinkStatus link = mqtt_link_status();
  VictronData d;
  victron_data_get(d);
  if (current == Page::Switches) switch_screen_update();
  bool live = updateDataStatus(link);  // before dimming, so it keeps its color
  ui_set_dim(!live);
  overview_screen_update(d);
  battery_screen_update(d);
  solar_screen_update(d);
  ac_screen_update(d);
  tanks_screen_update(d);
  int active = alarms_screen_update(d);
  ui_set_dim(false);
  if (switchbot_configured()) temps_screen_update();
  settings_screen_update();
  update_ui_tick(isDataPage(current));

  // Alarms dot (SPEC 6.2, 6.11): any device alarm or warning, or low SOC
  if (active) lv_obj_remove_flag(alarmDot, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(alarmDot, LV_OBJ_FLAG_HIDDEN);

  // A new (or worse) device alarm wakes the screen and shows Alarms, once per
  // alarm (SPEC 6.11). Low SOC only turns amber and shows the dot.
  if (d.alarmSerial != alarmSerialSeen) {
    alarmSerialSeen = d.alarmSerial;
    alarmCheckDue = false;
    Serial.println("Alarms: new device alarm, showing Alarms");
    snooze_wake();
    jumpToAlarms();
  } else if (alarmCheckDue && !waking && live) {
    alarmCheckDue = false;
    showPageAfterWaking(d);
  }
}

void nav_begin() {
  lv_obj_t* scr = lv_screen_active();
  lv_obj_clean(scr);
  lv_obj_set_style_bg_color(scr, lv_color_hex(BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  for (int i = 0; i < PAGE_COUNT; i++) pages[i] = makePage(scr);
  overview_screen_create(pages[(int)Page::Overview]);
  battery_screen_create(pages[(int)Page::Battery]);
  solar_screen_create(pages[(int)Page::Solar]);
  ac_screen_create(pages[(int)Page::Ac]);
  switch_screen_create(pages[(int)Page::Switches]);
  tanks_screen_create(pages[(int)Page::Tanks]);
  if (switchbot_configured()) temps_screen_create(pages[(int)Page::Temps]);
  settings_screen_create(pages[(int)Page::Settings]);
  alarms_screen_create(pages[(int)Page::Alarms]);

  buildBar(scr);
  // In the top padding, so it covers nothing; on the screen so it isn't dimmed
  dataStatus = ui_text(scr, "", &lv_font_montserrat_10, MUTED);
  lv_obj_align(dataStatus, LV_ALIGN_TOP_RIGHT, -PAD, 0);
  update_ui_create(scr);
  nav_show(Page::Overview);
  onUpdate(nullptr);
  updateTimer = lv_timer_create(onUpdate, UPDATE_MS, nullptr);

  lv_mem_monitor_t mon;
  lv_mem_monitor(&mon);
  Serial.printf("UI: built, LVGL memory %u%% used (%u of %u bytes free)\n", mon.used_pct,
                (unsigned)mon.free_size, (unsigned)mon.total_size);
}
