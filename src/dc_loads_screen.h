// DC loads (SPEC.md 6.3.1): one big number, opened by tapping the DC Loads tile
// on Overview. No button of its own in the bottom bar.
#pragma once

#include <lvgl.h>

#include "victron_data.h"

void dc_loads_screen_create(lv_obj_t* page);
void dc_loads_screen_update(const VictronData& d);
