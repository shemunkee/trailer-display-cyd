#include "switchbot_parse.h"

#include <stdlib.h>
#include <string.h>

// p is on the opening quote; returns just past the closing one
static const char* skipString(const char* p, const char* end) {
  for (p++; p < end && *p != '"'; p++)
    if (*p == '\\') p++;
  return p < end ? p + 1 : end;
}

// p is on a { or [; returns just past the matching one
static const char* skipNested(const char* p, const char* end) {
  int depth = 0;
  while (p < end) {
    if (*p == '"') {
      p = skipString(p, end);
      continue;
    }
    if (*p == '{' || *p == '[') depth++;
    if ((*p == '}' || *p == ']') && --depth == 0) return p + 1;
    p++;
  }
  return end;
}

bool sb_next_object(const char*& p, const char*& start, const char*& end) {
  while (*p && *p != '{' && *p != ']') p++;
  if (*p != '{') return false;
  const char* stop = p + strlen(p);
  start = p;
  end = p = skipNested(p, stop);
  return end[-1] == '}';
}

static const char* skipSpace(const char* p, const char* end) {
  while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
  return p;
}

const char* sb_find(const char* start, const char* end, const char* key) {
  size_t n = strlen(key);
  const char* p = start + 1;
  while (p < end && *p != '}') {
    if (*p != '"') {
      p++;
      continue;
    }
    const char* name = p + 1;
    p = skipString(p, end);
    bool same = (size_t)(p - 1 - name) == n && !memcmp(name, key, n);
    p = skipSpace(p, end);
    if (p >= end || *p != ':') return nullptr;
    p = skipSpace(p + 1, end);
    if (p >= end) return nullptr;
    if (same) return p;
    if (*p == '"') p = skipString(p, end);
    else if (*p == '{' || *p == '[') p = skipNested(p, end);
    else
      while (p < end && *p != ',' && *p != '}') p++;
  }
  return nullptr;
}

static unsigned hex4(const char* p, const char* end) {
  char h[5] = "";
  if (end - p < 4) return '?';
  memcpy(h, p, 4);
  return strtoul(h, nullptr, 16);
}

bool sb_text(const char* start, const char* end, const char* key, char* out, size_t len) {
  out[0] = 0;
  const char* p = sb_find(start, end, key);
  if (!p || *p == 'n' || *p == '{' || *p == '[') return false;
  size_t n = 0;
  if (*p != '"') {
    while (p < end && *p != ',' && *p != '}' && *p != ' ' && *p != '\r' && *p != '\n' && n < len - 1) out[n++] = *p++;
    out[n] = 0;
    return n > 0;
  }
  p++;
  while (p < end && *p != '"') {
    char u[4];
    size_t size = 1;
    if (*p == '\\' && p + 1 < end) {
      p++;
      if (*p == 'u') {
        unsigned c = hex4(p + 1, end);
        p += end - p > 5 ? 5 : 1;
        if (c >= 0xD800 && c < 0xE000) c = '?';  // half of an emoji: the fonts have none
        if (c < 0x20) c = ' ';
        if (c < 0x80) u[0] = c;
        else if (c < 0x800) {
          u[0] = 0xC0 | c >> 6, u[1] = 0x80 | (c & 63);
          size = 2;
        } else {
          u[0] = 0xE0 | c >> 12, u[1] = 0x80 | (c >> 6 & 63), u[2] = 0x80 | (c & 63);
          size = 3;
        }
      } else {
        u[0] = strchr("nrtbf", *p) ? ' ' : *p;
        p++;
      }
    } else {
      unsigned char c = *p;
      size = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
      if ((size_t)(end - p) < size) break;
      memcpy(u, p, size);
      p += size;
    }
    if (n + size > len - 1) break;
    memcpy(out + n, u, size);
    n += size;
  }
  out[n] = 0;
  return true;
}

bool sb_number(const char* start, const char* end, const char* key, float& out) {
  char buf[24];
  if (!sb_text(start, end, key, buf, sizeof(buf))) return false;
  char* stop;
  float f = strtof(buf, &stop);
  if (stop == buf) return false;
  out = f;
  return true;
}
