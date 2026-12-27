#include "snooze.h"

#include <Arduino.h>
#include <lvgl.h>

#include "display.h"
#include "board.h"
#include "logo_rgb565.h"
#include "mqtt_link.h"
#include "nav.h"
#include "net_config.h"
#include "settings.h"
#if __has_include("sleep_photo.h")  // not in git, see SPEC 6.10
#include "sleep_photo.h"
#define HAS_SLEEP_PHOTO 1
#endif
#include "theme.h"

static constexpr uint32_t LOGO_MS = 1000;
static constexpr uint32_t PHOTO_MS = 60000;      // before sleeping
static constexpr uint32_t PHOTO_WAKE_MS = 5000;  // after the waking tap
static constexpr uint32_t CHECK_MS = 100;

enum class State { Awake, Logo, Asleep, WakePhoto };

static State state = State::Awake;
static uint32_t logoShownAt = 0;
static uint32_t showMs = LOGO_MS;
static bool photo = false;       // this display shows the photo
static bool coverHeld = false;   // a finger is on the cover
static uint32_t wokeAt = 0;
static lv_image_dsc_t logoDsc;
static lv_obj_t* cover;  // full-screen black cover with the logo, on the top layer; also catches the wake tap

#ifdef HAS_SLEEP_PHOTO
// One display shows a photo instead of the logo (SPEC 6.10). It's picked by its name, kept
// here only as a hash (FNV-1a of the name in lowercase), since the code is public.
static bool showsPhoto() {
#ifdef SLEEP_PHOTO_PREVIEW  // to try it on another display
  return true;
#endif
  NetConfig net;
  net_config_load(net);
  String name = net.deviceName;
  name.trim();
  name.toLowerCase();
  uint64_t h = 0xcbf29ce484222325ULL;
  for (const char* c = name.c_str(); *c; c++) h = (h ^ (uint8_t)*c) * 0x100000001b3ULL;
  return h == 0xfb9292fcfd3c45c5ULL;
}
#endif

static void lightUp() {
  display_set_brightness(settings_get().brightnessPct);
  lv_display_trigger_activity(nullptr);
  bool slept = state == State::Asleep;
  state = State::Awake;
  if (!slept) return;
  mqtt_link_wake();
  nav_woke();
}

bool snooze_asleep() { return state == State::Asleep; }

void snooze_wake() {
  if (state == State::Awake) return;
  lv_obj_add_flag(cover, LV_OBJ_FLAG_HIDDEN);
  lightUp();
}

// The waking tap: light up on press, but keep the cover until the finger lifts,
// otherwise LVGL would hand the same press to whatever is underneath
static void onCover(lv_event_t* e) {
  coverHeld = lv_event_get_code(e) == LV_EVENT_PRESSED;
  if (coverHeld) {
    bool slept = state == State::Asleep;
    lightUp();
    if (slept && photo) {  // the cover, with the photo, stays a little longer; another tap skips it
      state = State::WakePhoto;
      wokeAt = millis();
    }
  } else if (state != State::WakePhoto) {  // RELEASED or PRESS_LOST
    lv_obj_add_flag(cover, LV_OBJ_FLAG_HIDDEN);
  }
}

static void tick(lv_timer_t*) {
  switch (state) {
    case State::Awake:
      // The snooze time counts from when live data shows, not from the waking tap
      if (mqtt_link_waking()) lv_display_trigger_activity(nullptr);
      if (lv_display_get_inactive_time(nullptr) >= settings_get().snoozeSec * 1000UL) {
        lv_obj_move_foreground(cover);  // above anything else on the top layer, like the Data source menu
        lv_obj_remove_flag(cover, LV_OBJ_FLAG_HIDDEN);
        logoShownAt = millis();
        state = State::Logo;
        Serial.println("Snooze: showing the logo");
      }
      break;
    case State::Logo:
      if (millis() - logoShownAt >= showMs) {
        display_set_brightness(0);
        state = State::Asleep;
        mqtt_link_sleep();
        Serial.println("Snooze: screen off");
      }
      break;
    case State::Asleep:
      break;
    case State::WakePhoto:
      if (millis() - wokeAt >= PHOTO_WAKE_MS && !coverHeld) snooze_wake();
      break;
  }
}

void snooze_begin() {
  // The logo is the original artwork in RGB565, cropped, in flash
  logoDsc.header.magic = LV_IMAGE_HEADER_MAGIC;
  logoDsc.header.cf = LV_COLOR_FORMAT_RGB565;
  logoDsc.header.w = LOGO_W;
  logoDsc.header.h = LOGO_H;
  logoDsc.header.stride = LOGO_W * 2;
  logoDsc.data_size = sizeof(logo_rgb565);
  logoDsc.data = reinterpret_cast<const uint8_t*>(logo_rgb565);
#ifdef HAS_SLEEP_PHOTO
  photo = showsPhoto();
  if (photo) {
    logoDsc.header.w = SLEEP_PHOTO_W;
    logoDsc.header.h = SLEEP_PHOTO_H;
    logoDsc.header.stride = SLEEP_PHOTO_W * 2;
    logoDsc.data_size = sizeof(sleep_photo);
    logoDsc.data = reinterpret_cast<const uint8_t*>(sleep_photo);
    showMs = PHOTO_MS;
  }
#endif

  cover = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(cover);
  lv_obj_set_size(cover, SCREEN_W, SCREEN_H);
  lv_obj_set_style_bg_color(cover, lv_color_hex(theme::BG), 0);
  lv_obj_set_style_bg_opa(cover, LV_OPA_COVER, 0);
  lv_obj_remove_flag(cover, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t* logo = lv_image_create(cover);  // not clickable, so taps reach the cover
  lv_image_set_src(logo, &logoDsc);
  if (photo) lv_obj_center(logo);
  else lv_obj_set_pos(logo, LOGO_X, LOGO_Y);
  // For bring-up: the logo once didn't show (black screen). This says whether
  // LVGL took the image and where it sits.
  lv_obj_update_layout(cover);
  lv_area_t a;
  lv_obj_get_coords(logo, &a);
  lv_image_header_t hdr;
  bool decodable = lv_image_decoder_get_info(&logoDsc, &hdr) == LV_RESULT_OK;
  Serial.printf("Snooze: logo %s (%dx%d), placed at %d,%d to %d,%d\n", decodable ? "readable" : "NOT readable",
                decodable ? (int)hdr.w : 0, decodable ? (int)hdr.h : 0, (int)a.x1, (int)a.y1, (int)a.x2, (int)a.y2);
  lv_obj_add_flag(cover, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(cover, LV_OBJ_FLAG_PRESS_LOCK);  // the press stays on the cover even if the finger slides
  lv_obj_add_flag(cover, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(cover, onCover, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(cover, onCover, LV_EVENT_RELEASED, nullptr);
  lv_obj_add_event_cb(cover, onCover, LV_EVENT_PRESS_LOST, nullptr);

  lv_timer_create(tick, CHECK_MS, nullptr);
}
