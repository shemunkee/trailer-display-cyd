// Mac simulator (env:sim): the trailer display's screens in a window on the Mac.
// The screens, nav, snooze, settings and data parser are the same code the boards
// run (src/); sim/ only stands in for the hardware. See sim/README.md.
#include <SDL.h>
#include <lvgl.h>

#include "Arduino.h"
#include "board.h"
#include "display.h"
#include "mqtt_link.h"
#include "nav.h"
#include "net_config.h"
#include "ota.h"
#include "settings.h"
#include "snooze.h"
#include "version.h"

void sim_display_create_dimmer();

static uint32_t tickMs() { return SDL_GetTicks(); }

// Saves what the screen shows now as a PPM image (open in Preview), straight from
// the frame buffer, so it works without screen-recording permission.
static bool saveShot(lv_display_t* disp, const char* path) {
  lv_refr_now(disp);
  lv_draw_buf_t* buf = lv_display_get_buf_active(disp);
  if (!buf || !buf->data) return false;
  FILE* f = fopen(path, "wb");
  if (!f) return false;
  int w = buf->header.w, h = buf->header.h;
  fprintf(f, "P6\n%d %d\n255\n", w, h);
  for (int y = 0; y < h; y++) {
    const uint16_t* row = (const uint16_t*)(buf->data + y * buf->header.stride);
    for (int x = 0; x < w; x++) {
      uint16_t c = row[x];
      uint8_t rgb[3] = {(uint8_t)(((c >> 11) & 0x1F) * 255 / 31), (uint8_t)(((c >> 5) & 0x3F) * 255 / 63),
                        (uint8_t)((c & 0x1F) * 255 / 31)};
      fwrite(rgb, 1, 3, f);
    }
  }
  fclose(f);
  return true;
}

// --shots DIR: show each page in turn, save it as DIR/<n>-<page>.ppm, then quit
static void takeShots(lv_display_t* disp, const char* dir) {
  static const char* names[] = {"overview", "battery", "solar", "ac", "tanks", "alarms", "settings"};
  for (int i = 0; i < (int)Page::Count; i++) {
    nav_show((Page)i);
    uint32_t until = millis() + 700;  // let the 500 ms refresh fill in the values
    while (millis() < until) {
      lv_timer_handler();
      SDL_Delay(5);
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%d-%s.ppm", dir, i + 1, names[i]);
    printf("Simulator: %s %s\n", saveShot(disp, path) ? "saved" : "could not save", path);
  }
  exit(0);
}

int main(int argc, char** argv) {
  // --zoom N scales the window (default 2: the CYD's 320x240 is tiny on a Mac screen)
  int zoom = 2;
  const char* shotsDir = nullptr;  // --shots DIR: save a picture of every page and quit
  for (int i = 1; i + 1 < argc; i++) {
    if (!strcmp(argv[i], "--zoom")) zoom = constrain(atoi(argv[i + 1]), 1, 4);
    if (!strcmp(argv[i], "--shots")) shotsDir = argv[i + 1];
  }

  setvbuf(stdout, nullptr, _IOLBF, 0);
  printf("Trailer display simulator, firmware %s, %dx%d screen\n", FW_VERSION, SCREEN_W, SCREEN_H);
  printf("Keys: 1 shore, 2 generator, 3 no AC, A overload, W battery warning, E MPPT error, L low battery,\n"
         "      T tank sensor problem, X data stops (STALE), C connection lost\n");

  ota_begin();
  settings_load();
  NetConfig net;
  net_config_load(net);
  if (net_config_take_setup_request()) printf("Simulator: setup isn't simulated; showing the screens\n");

  lv_init();
  lv_tick_set_cb(tickMs);
  lv_display_t* disp = lv_sdl_window_create(SCREEN_W, SCREEN_H);
  lv_sdl_window_set_zoom(disp, zoom);
  lv_sdl_window_set_title(disp, "Trailer display (simulator)");
  lv_sdl_mouse_create();
  sim_display_create_dimmer();
  display_set_brightness(settings_get().brightnessPct);

  mqtt_link_begin();
  nav_begin();
  snooze_begin();

  if (shotsDir) {
    uint32_t until = millis() + 1500;  // a few data updates first
    while (millis() < until) {
      lv_timer_handler();
      SDL_Delay(5);
    }
    takeShots(disp, shotsDir);
  }

  for (;;) {
    uint32_t wait = lv_timer_handler();
    ota_loop();
    SDL_Delay(wait < 5 ? wait : 5);
  }
}
