// Temperatures (SPEC.md 6.13): SwitchBot thermometers, one per line. Only on a display
// whose config has a SwitchBot key.
#pragma once

#include <lvgl.h>
#include <stddef.h>
#include <stdint.h>

void temps_screen_create(lv_obj_t* page);
void temps_screen_update();
// For the line at the top right: what's wrong (nullptr if nothing), and when the values were read
const char* temps_screen_problem();
uint32_t temps_screen_read_ms();
