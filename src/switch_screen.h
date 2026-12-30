// Switches (SPEC.md 6.14): the Shelly plugs and switches, one per line. One tap switches,
// no confirmation. With more than five, the last row turns the page.
#pragma once

#include <lvgl.h>
#include <stdint.h>

void switch_screen_create(lv_obj_t* page);
void switch_screen_update();
// For the line at the top right: what's wrong (nullptr if nothing), and when the values were read
const char* switch_screen_problem();
uint32_t switch_screen_read_ms();
