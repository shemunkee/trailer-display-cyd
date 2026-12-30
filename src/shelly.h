// Shelly plugs and switches on the trailer's WiFi (SPEC.md 5.9): found by mDNS, read and
// switched directly over HTTP, no cloud or account. Nothing to set up. Only looked for and
// read while the Switches page is open.
#pragma once

#include <Arduino.h>

constexpr int SHELLY_MAX = 10;          // switches; one device can have several
constexpr size_t SHELLY_NAME_MAX = 20;  // bytes

enum class ShellyState : uint8_t {
  Unknown,  // not read yet
  Off,
  On,
  Offline,  // stopped answering
  Locked,   // has a password, which this doesn't support
};

struct ShellySwitch {
  uint16_t id = 0;  // for shelly_set(); stays the same until a restart
  char name[SHELLY_NAME_MAX + 1] = "";
  ShellyState state = ShellyState::Unknown;
  bool busy = false;   // a tap is on its way
  bool fault = false;  // it reports a problem, such as an overload
  float watts = NAN;   // NAN: it doesn't measure
};

struct ShellyStatus {
  ShellySwitch switches[SHELLY_MAX];  // by name
  int count = 0;
  bool searched = false;  // looked at least once since the start
  uint32_t readMs = 0;    // millis() of the last answer, 0 = none
};

// From the UI
void shelly_show(bool open);  // the Switches page opened or closed
ShellyStatus shelly_status();
void shelly_set(uint16_t id, bool on);

// From the network task, with the WiFi up. MQTT can stay connected.
bool shelly_due();
void shelly_run();  // one step: a tap, a search or one reading
