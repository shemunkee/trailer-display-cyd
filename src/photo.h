// Full-screen JPEG photos for LVGL (SPEC.md 6.10). Unpacked in rows of 16 lines, so a photo
// needs about 14 KB of memory while it's shown, not the 150 KB of the whole picture.
#pragma once

#include <lvgl.h>

// Makes dsc a picture LVGL can draw. The JPEG must be 320 wide or less and stay in memory.
void photo_begin(lv_image_dsc_t& dsc, const uint8_t* jpeg, size_t size, int w, int h);
void photo_change(lv_image_dsc_t& dsc, const uint8_t* jpeg, size_t size);  // then invalidate its widget
void photo_free();  // gives the memory back; the next draw takes it again
