// Optional SwitchBot thermometers, read from SwitchBot's cloud (SPEC.md 5.8).
// Only asked while the Temperatures page is open, because MQTT has to pause: two
// secure connections don't fit in memory. Read only: the key could also control the
// account's devices, so this only ever sends GET requests, and only to SwitchBot.
#pragma once

#include <Arduino.h>

constexpr int SWITCHBOT_MAX = 5;           // rows on the page
constexpr size_t SWITCHBOT_NAME_MAX = 20;  // bytes

struct SwitchbotSensor {
  char name[SWITCHBOT_NAME_MAX + 1] = "";
  float tempC = NAN, humidity = NAN;  // NAN: no reading
  int8_t battery = -1;                // percent, -1 unknown
};

enum class SwitchbotProblem : uint8_t { None, NoWifi, Refused, NoAnswer, NoSensors };

struct SwitchbotStatus {
  SwitchbotSensor sensors[SWITCHBOT_MAX];
  int count = 0;
  uint32_t readMs = 0;  // millis() of the last full reading, 0 = none since the start
  SwitchbotProblem problem = SwitchbotProblem::None;
};

void switchbot_begin(const String& token, const String& key, const String& names);
bool switchbot_configured();

// From the UI
void switchbot_show(bool open);  // the Temperatures page opened or closed
SwitchbotStatus switchbot_status();

// From the network task
bool switchbot_due();      // the page is open and the values are a minute old
void switchbot_no_wifi();  // it was due, but the WiFi can't be joined
void switchbot_run();      // blocking; WiFi up, MQTT closed. Stops when the page closes
