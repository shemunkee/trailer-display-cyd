// Firmware updates over WiFi from GitHub releases (SPEC.md 5.7).
// Live data comes first: the network task only checks by itself once the screen has
// gone off, before it turns the WiFi off (at most once a day), and installs a newer
// version right then. Settings can ask for a check or install at any time; MQTT
// pauses for it. It only installs
// if the release manifest is signed with our key and the file matches it, and
// never to an older version. A new version that doesn't run for 60 s is rolled
// back by the bootloader.
#pragma once

#include <stdint.h>

enum class OtaState : uint8_t {
  Off,            // OTA_REPO not set in include/version.h
  Idle,           // no check yet
  Checking,
  UpToDate,
  Available,      // newer signed version found; waiting for a tap
  CheckFailed,
  Installing,     // downloading and writing; see progress
  InstallFailed,  // still Available to retry
  Restarting,
};

struct OtaStatus {
  OtaState state = OtaState::Idle;
  char latest[16] = "";   // newest version found, e.g. "1.0.1"
  uint8_t progress = 0;   // 0-100 while installing
  char message[48] = "";  // why a check or install failed
  bool rolledBack = false;  // the last update didn't start and was undone
  bool quiet = false;       // automatic install in the dark: don't wake the screen to show it
  uint16_t checksDone = 0;   // counts finished checks, so the UI knows when an asked check is done
};

void ota_begin();  // at boot, before anything uses the status
void ota_loop();   // from loop(): keeps a new version once it has run 60 s
OtaStatus ota_status();
const char* ota_version();  // this firmware, e.g. "1.0.0"

// From the UI
void ota_request_check();
void ota_request_install();

// From the network task, with WiFi up
bool ota_work_due();  // a check or install was asked for from the screen
void ota_run();       // blocking; MQTT must be disconnected first (frees memory for TLS)
// Screen just went off: the daily check if it's due, then the install if there's a newer
// version. Stops between steps, and doesn't start an install, once awake() says so.
void ota_before_sleep(bool (*awake)());
