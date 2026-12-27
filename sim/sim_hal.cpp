// Mac simulator (env:sim): Arduino time, Serial, ESP and Preferences, plus the
// board pieces the shared code calls (display, touch, calibration).
#include <SDL.h>
#include <lvgl.h>
#include <sys/stat.h>

#include <fstream>
#include <map>

#include "Arduino.h"
#include "Preferences.h"
#include "calibration.h"
#include "display.h"
#include "touch.h"

SimSerial Serial;
SimEsp ESP;

uint32_t millis() { return SDL_GetTicks(); }
void delay(uint32_t ms) { SDL_Delay(ms); }

void SimEsp::restart() {
  printf("Simulator: the board would restart here; closing the simulator instead\n");
  exit(0);
}

// ---------- Preferences, in ~/.config/trailer-display/sim-nvs.txt ----------

static std::map<std::string, std::string>& store() {
  static std::map<std::string, std::string> s;
  return s;
}

static std::string storePath() {
  const char* home = getenv("HOME");
  return std::string(home ? home : ".") + "/.config/trailer-display/sim-nvs.txt";
}

static void storeLoad() {
  static bool loaded = false;
  if (loaded) return;
  loaded = true;
  std::ifstream in(storePath());
  std::string line;
  while (std::getline(in, line)) {
    auto eq = line.find('=');
    if (eq != std::string::npos) store()[line.substr(0, eq)] = line.substr(eq + 1);
  }
}

static void storeSave() {
  const char* home = getenv("HOME");
  std::string dir = std::string(home ? home : ".") + "/.config";
  mkdir(dir.c_str(), 0755);
  dir += "/trailer-display";
  mkdir(dir.c_str(), 0700);
  std::ofstream out(storePath(), std::ios::trunc);
  for (auto& kv : store()) out << kv.first << "=" << kv.second << "\n";
}

bool Preferences::begin(const char* ns, bool) {
  storeLoad();
  ns_ = ns;
  return true;
}

bool Preferences::isKey(const char* key) const { return store().count(full(key)) > 0; }

bool Preferences::remove(const char* key) {
  bool had = store().erase(full(key)) > 0;
  if (had) storeSave();
  return had;
}

bool Preferences::clear() {
  std::string prefix = ns_ + "/";
  for (auto it = store().begin(); it != store().end();) {
    if (it->first.rfind(prefix, 0) == 0) it = store().erase(it);
    else ++it;
  }
  storeSave();
  return true;
}

String Preferences::getString(const char* key, const String& def) const {
  auto it = store().find(full(key));
  return it == store().end() ? def : String(it->second);
}

size_t Preferences::putString(const char* key, const String& v) {
  store()[full(key)] = v.c_str();
  storeSave();
  return v.length();
}

static long getNum(const std::string& k, long def) {
  auto it = store().find(k);
  return it == store().end() ? def : atol(it->second.c_str());
}

static void putNum(const std::string& k, long v) {
  store()[k] = std::to_string(v);
  storeSave();
}

uint8_t Preferences::getUChar(const char* key, uint8_t def) const { return (uint8_t)getNum(full(key), def); }
size_t Preferences::putUChar(const char* key, uint8_t v) { putNum(full(key), v); return 1; }
uint16_t Preferences::getUShort(const char* key, uint16_t def) const { return (uint16_t)getNum(full(key), def); }
size_t Preferences::putUShort(const char* key, uint16_t v) { putNum(full(key), v); return 2; }
bool Preferences::getBool(const char* key, bool def) const { return getNum(full(key), def) != 0; }
size_t Preferences::putBool(const char* key, bool v) { putNum(full(key), v); return 1; }

// ---------- display: brightness shown as a dark layer over the window ----------

static lv_obj_t* dimmer;

void sim_display_create_dimmer() {
  dimmer = lv_obj_create(lv_layer_sys());
  lv_obj_remove_style_all(dimmer);
  lv_obj_set_size(dimmer, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_bg_color(dimmer, lv_color_black(), 0);
  lv_obj_remove_flag(dimmer, LV_OBJ_FLAG_CLICKABLE);  // taps go through, like light does
  lv_obj_remove_flag(dimmer, LV_OBJ_FLAG_SCROLLABLE);
}

void display_set_brightness(uint8_t pct) {
  if (!dimmer) return;
  // 0 = backlight off (snooze). Otherwise darken a little, so the Brightness setting shows.
  lv_opa_t opa = pct == 0 ? LV_OPA_COVER : (lv_opa_t)((100 - pct) * 255 * 6 / 1000);
  lv_obj_set_style_bg_opa(dimmer, opa, 0);
}

void display_begin() {}
void display_lvgl_begin() {}
void display_refresh() { lv_obj_invalidate(lv_screen_active()); }

void display_set_flipped(bool f) {
  // The window can't turn upside down; the setting is still saved and shown in Settings.
  printf("Simulator: USB side %s (the window doesn't rotate)\n", f ? "left" : "right");
}

// ---------- touch and calibration: the mouse needs neither ----------

void touch_begin() {}
bool touch_raw(int16_t&, int16_t&) { return false; }
void touch_set_calibration(const float*) {}
static bool touchFlipped = false;
void touch_set_flipped(bool f) { touchFlipped = f; }
bool touch_flipped() { return touchFlipped; }
bool touch_point(int16_t&, int16_t&) { return false; }
void touch_lvgl_begin() {}
bool touch_last(int16_t&, int16_t&) { return false; }

bool calibration_load() { return true; }
bool calibration_boot_hold() { return false; }
void calibration_run() { printf("Simulator: touch calibration isn't needed with a mouse\n"); }
