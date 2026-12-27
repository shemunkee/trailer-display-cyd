#include "photo.h"

#include <Arduino.h>
#include <src/draw/lv_image_decoder_private.h>
#include <src/libs/tjpgd/tjpgd.h>

static constexpr int MAX_W = 320;
static constexpr int ROW_H = 16;          // the tallest JPEG block row
static constexpr size_t POOL_SIZE = 4096; // what the decoder's authors recommend

// The screen is drawn top to bottom in strips, so the decoder keeps its place in the JPEG
// from one strip to the next, and only starts over when asked for something higher up.
struct Work {
  JDEC jd;
  size_t pos;       // read position in the JPEG
  int nextRow;      // block row to unpack next
  int row;          // block row in px, -1 = none
  lv_draw_buf_t line;
  uint8_t pool[POOL_SIZE] __attribute__((aligned(4)));
  uint16_t px[MAX_W * ROW_H];
};

static Work* work = nullptr;
static const lv_image_dsc_t* photo = nullptr;

static size_t readJpeg(JDEC*, uint8_t* to, size_t n) {
  n = min(n, (size_t)photo->data_size - work->pos);
  if (to) memcpy(to, photo->data + work->pos, n);
  work->pos += n;
  return n;
}

static bool restart() {
  work->pos = 0;
  work->nextRow = 0;
  work->row = -1;
  if (jd_prepare(&work->jd, readJpeg, work->pool, POOL_SIZE, nullptr) != JDR_OK) return false;
  work->jd.scale = 0;
  work->jd.rst = work->jd.rsc = 0;
  memset(work->jd.dcv, 0, sizeof(work->jd.dcv));
  return work->jd.width == photo->header.w && work->jd.height == photo->header.h;
}

static bool unpackNextRow() {
  JDEC& jd = work->jd;
  int bw = jd.msx * 8, bh = jd.msy * 8;
  int top = work->nextRow * bh;
  for (int x = 0; x < jd.width; x += bw) {
    if (jd.nrst && jd.rst++ == jd.nrst) {
      if (jd_restart(&jd, jd.rsc++) != JDR_OK) return false;
      jd.rst = 1;
    }
    if (jd_mcu_load(&jd) != JDR_OK || jd_mcu_output(&jd, nullptr, x, top) != JDR_OK) return false;
    int w = min(bw, jd.width - x), h = min(bh, jd.height - top);
    const uint8_t* p = (const uint8_t*)jd.workbuf;  // blue, green, red
    for (int y = 0; y < h; y++)
      for (int i = 0; i < w; i++, p += 3)
        work->px[y * MAX_W + x + i] = (p[2] >> 3) << 11 | (p[1] >> 2) << 5 | p[0] >> 3;
  }
  work->row = work->nextRow++;
  return true;
}

static lv_result_t onInfo(lv_image_decoder_t*, lv_image_decoder_dsc_t* dsc, lv_image_header_t* header) {
  if (!photo || dsc->src != photo) return LV_RESULT_INVALID;
  *header = photo->header;
  header->cf = LV_COLOR_FORMAT_RGB565;
  header->stride = header->w * 2;
  return LV_RESULT_OK;
}

static lv_result_t onOpen(lv_image_decoder_t*, lv_image_decoder_dsc_t*) {
  if (work) return LV_RESULT_OK;
  work = (Work*)malloc(sizeof(Work));
  if (work && restart()) return LV_RESULT_OK;
  Serial.printf("Photo: can't show it (%s)\n", work ? "bad JPEG" : "not enough memory");
  photo_free();
  return LV_RESULT_INVALID;
}

// LVGL asks for the part it needs, one line per call
static lv_result_t onArea(lv_image_decoder_t*, lv_image_decoder_dsc_t* dsc, const lv_area_t* full, lv_area_t* got) {
  if (!work) return LV_RESULT_INVALID;
  int y = got->y1 == LV_COORD_MIN ? full->y1 : got->y1 + 1;
  if (y > full->y2) return LV_RESULT_INVALID;
  int bh = work->jd.msy * 8;
  int row = y / bh;
  if (row != work->row) {
    if (row < work->nextRow && !restart()) return LV_RESULT_INVALID;
    while (work->row != row)
      if (!unpackNextRow()) return LV_RESULT_INVALID;
  }
  *got = {full->x1, y, full->x2, y};
  lv_draw_buf_t& b = work->line;
  memset(&b, 0, sizeof(b));
  b.header.magic = LV_IMAGE_HEADER_MAGIC;
  b.header.cf = LV_COLOR_FORMAT_RGB565;
  b.header.w = lv_area_get_width(got);
  b.header.h = 1;
  b.header.stride = b.header.w * 2;
  b.data_size = b.header.stride;
  b.data = (uint8_t*)&work->px[(y - row * bh) * MAX_W + full->x1];
  dsc->decoded = &b;
  return LV_RESULT_OK;
}

static void onClose(lv_image_decoder_t*, lv_image_decoder_dsc_t*) {}  // photo_free() does it

void photo_begin(lv_image_dsc_t& dsc, const uint8_t* jpeg, size_t size, int w, int h) {
  memset(&dsc, 0, sizeof(dsc));
  dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
  dsc.header.cf = LV_COLOR_FORMAT_RAW;
  dsc.header.w = w;
  dsc.header.h = h;
  dsc.data = jpeg;
  dsc.data_size = size;
  if (!photo) {
    lv_image_decoder_t* d = lv_image_decoder_create();
    lv_image_decoder_set_info_cb(d, onInfo);
    lv_image_decoder_set_open_cb(d, onOpen);
    lv_image_decoder_set_get_area_cb(d, onArea);
    lv_image_decoder_set_close_cb(d, onClose);
  }
  photo = &dsc;
}

void photo_change(lv_image_dsc_t& dsc, const uint8_t* jpeg, size_t size) {
  photo_free();
  dsc.data = jpeg;
  dsc.data_size = size;
}

void photo_free() {
  free(work);
  work = nullptr;
}
