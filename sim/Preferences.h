// Mac simulator (env:sim): the ESP32 Preferences (NVS) API, saved to a text file
// so settings survive a restart of the simulator, as they do on the board.
// File: ~/.config/trailer-display/sim-nvs.txt (one "namespace/key=value" per line).
#pragma once

#include <stdint.h>

#include "Arduino.h"

class Preferences {
 public:
  bool begin(const char* ns, bool readOnly = false);
  void end() {}
  bool remove(const char* key);
  bool clear();

  String getString(const char* key, const String& def = String()) const;
  size_t putString(const char* key, const String& v);
  uint8_t getUChar(const char* key, uint8_t def = 0) const;
  size_t putUChar(const char* key, uint8_t v);
  uint16_t getUShort(const char* key, uint16_t def = 0) const;
  size_t putUShort(const char* key, uint16_t v);
  bool getBool(const char* key, bool def = false) const;
  size_t putBool(const char* key, bool v);
  bool isKey(const char* key) const;

 private:
  std::string ns_;
  std::string full(const char* key) const { return ns_ + "/" + key; }
};
