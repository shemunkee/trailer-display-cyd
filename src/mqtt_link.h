// Data link to the Victron system (SPEC.md 5): one WiFi, shared with the Cerbo.
// Each attempt joins it, tries the Cerbo's broker directly (local), and falls
// back to VRM over the same WiFi (cloud). Runs in its own task on core 0 so
// blocking connects never freeze the UI.
#pragma once

#include <stddef.h>
#include <stdint.h>

enum class LinkMode : uint8_t { None, Local, Cloud };

enum class LinkState : uint8_t {
  Off,             // not started (setup mode)
  NoNetwork,       // nothing saved in setup
  Scanning,
  NetworkMissing,  // saved WiFi not in range
  Joining,
  JoinFailed,
  CerboNotFound,   // local: the Cerbo address didn't resolve (and no cloud to fall back on)
  WrongCerbo,      // local: a Cerbo answered, but its portal ID isn't the one in setup
  Connecting,
  LoginRejected,   // local: GX login refused; cloud: VRM token rejected
  ConnectFailed,
  FindingPortal,
  NoPortal,        // local: not discovered and none saved in setup
  Loading,         // subscribed, waiting for full_publish_completed
  Live,
};

struct LinkStatus {
  LinkMode mode = LinkMode::None;
  LinkState state = LinkState::Off;
  int mqttRc = 0;  // PubSubClient state() after a failed connect
  uint32_t lastKeepaliveMs = 0;
  uint32_t messages = 0;
  uint16_t pathsSeen = 0, pathsTotal = 0;
  // Being connected to VRM doesn't mean the trailer is (SPEC 5.6)
  uint32_t lastDataMs = 0;  // millis() of the last live value from the Cerbo, 0 = none since start
  bool silent = false;      // connected, but the Cerbo has sent nothing for 30 s
};

void mqtt_link_begin();  // starts the network task
// Screen off (SPEC 6.10): closes MQTT, lets a due update check run, then turns the
// WiFi off until the screen wakes. Both return at once; the network task does it.
void mqtt_link_sleep();
void mqtt_link_wake();
void mqtt_link_nudge();  // don't wait for the next retry: there's something to fetch
bool mqtt_link_waking();  // first connection after starting or waking still under way (30 s at most)
LinkStatus mqtt_link_status();
void mqtt_link_status_text(char* buf, size_t len);  // short, without the mode
