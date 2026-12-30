// Picks values out of SwitchBot's JSON answers (SPEC.md 5.8). No hardware or
// Arduino in here, so it can be tested on a computer.
#pragma once

#include <stddef.h>

// The next {...} in an array, starting anywhere inside it. Moves p past it; false at the end.
bool sb_next_object(const char*& p, const char*& start, const char*& end);

// Where the value of a key directly inside the object at `start` begins, or nullptr
const char* sb_find(const char* start, const char* end, const char* key);

// The same value as text: a string without its quotes, or a number as written. False if
// it's missing, null, or a list or object. Cut to fit, never in the middle of a character.
bool sb_text(const char* start, const char* end, const char* key, char* out, size_t len);
bool sb_number(const char* start, const char* end, const char* key, float& out);
