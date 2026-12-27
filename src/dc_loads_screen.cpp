#include "dc_loads_screen.h"

#include "theme.h"
#include "ui.h"

using namespace theme;

static lv_obj_t* value;

void dc_loads_screen_create(lv_obj_t* page) {
  lv_obj_t* card = ui_card(page, 0, 0, 296, 176);  // the whole content area
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(card, 2, 0);
  lv_obj_t* title = ui_text(card, "DC LOADS", &lv_font_montserrat_14, MUTED);
  lv_obj_set_style_text_letter_space(title, 1, 0);
  value = ui_text(card, "--", &lv_font_montserrat_48, DC);
}

void dc_loads_screen_update(const VictronData& d) {
  char buf[24];
  ui_fmt_watts(buf, sizeof(buf), d.dcLoadWatts);
  ui_set_text(value, buf);
  ui_set_color(value, DC);
}
