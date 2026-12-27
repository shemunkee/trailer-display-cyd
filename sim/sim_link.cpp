// Mac simulator (env:sim): a simulated trailer in place of the MQTT link, and OTA
// in place of GitHub updates. The simulated trailer sends the same N/<portal>/...
// messages the Cerbo does, through the real parser (victron_data_on_message), so
// the screens see exactly what they would on the board.
//
// Keys (click the window first):
//   1 shore power   2 generator   3 no AC input
//   A Quattro overload alarm on/off      W battery warning on/off
//   E Driver MPPT error on/off           L low battery on/off
//   T Passenger tank sensor problem on/off
//   X data stops arriving (STALE after 30 s)   C connection lost (NO CONNECTION)
//   after X or C, any key resumes
#include <SDL.h>
#include <lvgl.h>

#include "Arduino.h"
#include "mqtt_link.h"
#include "ota.h"
#include "version.h"
#include "victron_data.h"

// ---------- simulated trailer ----------

namespace {

constexpr int VEBUS = 276, SHUNT = 279, MPPT_DRIVER = 277, MPPT_PASSENGER = 278, TANK_DRIVER = 20, TANK_PASSENGER = 21;
constexpr float LB_PER_M3 = 264.172f * 4.24f;  // SPEC 5.5
constexpr float BOTTLE_M3 = 20.0f / LB_PER_M3;   // 20 lb bottles

enum class Ac { Shore, Generator, None };

struct Sim {
  Ac ac = Ac::Shore;
  bool overload = false, battWarning = false, mpptError = false, lowSoc = false, tankProblem = false;
  bool stopped = false;   // X: link up, nothing arriving
  bool linkDown = false;  // C: link down
  float soc = 78.0f;
  uint32_t tick = 0;
} sim;

void send(const char* path, const char* json) {
  victron_data_on_message(path, (const uint8_t*)json, (unsigned)strlen(json));
}

void sendNum(const char* path, double v, int decimals = 2) {
  char buf[48];
  snprintf(buf, sizeof(buf), "{\"value\": %.*f}", decimals, v);
  send(path, buf);
}

void sendInt(const char* path, int v) {
  char buf[32];
  snprintf(buf, sizeof(buf), "{\"value\": %d}", v);
  send(path, buf);
}

void sendStr(const char* path, const char* s) {
  char buf[64];
  snprintf(buf, sizeof(buf), "{\"value\": \"%s\"}", s);
  send(path, buf);
}

void sendNull(const char* path) { send(path, "{\"value\": null}"); }

void sendf(const char* fmt, int inst, const char* kind, double v, int decimals = 2) {
  char path[64];
  snprintf(path, sizeof(path), fmt, inst);
  if (!strcmp(kind, "int")) sendInt(path, (int)v);
  else sendNum(path, v, decimals);
}

void sendfStr(const char* fmt, int inst, const char* s) {
  char path[64];
  snprintf(path, sizeof(path), fmt, inst);
  sendStr(path, s);
}

float jitter(float span) { return ((float)rand() / RAND_MAX - 0.5f) * 2 * span; }

// Names, tank setup and the other values that rarely change (the Cerbo's full publish)
void sendStatic() {
  sendfStr("solarcharger/%d/CustomName", MPPT_DRIVER, "Driver");
  sendfStr("solarcharger/%d/CustomName", MPPT_PASSENGER, "Passenger");
  sendfStr("tank/%d/CustomName", TANK_DRIVER, "Driver Side Tank");
  sendfStr("tank/%d/CustomName", TANK_PASSENGER, "Passenger Side Tank");
  for (int t : {TANK_DRIVER, TANK_PASSENGER}) {
    sendf("tank/%d/FluidType", t, "int", FLUID_LPG);
    sendf("tank/%d/Capacity", t, "num", BOTTLE_M3, 5);
  }
  sendf("vebus/%d/Ac/ActiveIn/CurrentLimit", VEBUS, "num", 30.0, 1);
  send("full_publish_completed", "{\"value\": 1}");
}

void sendAlarms() {
  sendf("vebus/%d/Alarms/Overload", VEBUS, "int", sim.overload ? 2 : 0);
  sendf("vebus/%d/Alarms/L1/Overload", VEBUS, "int", sim.overload ? 2 : 0);
  sendf("battery/%d/Alarms/LowVoltage", SHUNT, "int", sim.battWarning ? 1 : 0);
  sendf("solarcharger/%d/ErrorCode", MPPT_DRIVER, "int", sim.mpptError ? 33 : 0);  // 33 = PV over voltage
  sendf("solarcharger/%d/ErrorCode", MPPT_PASSENGER, "int", 0);
}

void sendTanks() {
  struct { int inst; float level; bool problem; } tanks[] = {
      {TANK_DRIVER, 62.0f + jitter(0.4f), false},
      {TANK_PASSENGER, 18.0f + jitter(0.4f), sim.tankProblem},
  };
  for (auto& t : tanks) {
    char path[48];
    snprintf(path, sizeof(path), "tank/%d/Status", t.inst);
    sendInt(path, t.problem ? 1 : 0);  // 1 = Disconnected
    snprintf(path, sizeof(path), "tank/%d/Level", t.inst);
    if (t.problem) sendNull(path);
    else sendNum(path, t.level, 1);
    snprintf(path, sizeof(path), "tank/%d/Remaining", t.inst);
    if (t.problem) sendNull(path);
    else sendNum(path, BOTTLE_M3 * t.level / 100.0f, 5);
  }
}

// Every second: values that change all the time, as the Cerbo sends them
void sendLive() {
  sim.tick++;
  // Solar: a slow swell, so the numbers move
  float sun = 0.75f + 0.25f * sinf(sim.tick / 40.0f);
  float driver = 210.0f * sun + jitter(6), passenger = 185.0f * sun + jitter(6);
  if (sim.mpptError) driver = 0;
  float loads = 420.0f + jitter(25);
  float acIn = 0;
  if (sim.ac == Ac::Shore) acIn = loads + 260.0f + jitter(15);
  else if (sim.ac == Ac::Generator) acIn = loads + 900.0f + jitter(40);
  if (sim.overload) loads = 3350.0f + jitter(40);

  float battWatts = driver + passenger + acIn - loads - 15.0f;
  float target = sim.lowSoc ? 24.0f : 78.0f;
  sim.soc += (target - sim.soc) * 0.08f + battWatts / 400000.0f;
  float volts = 48.6f + sim.soc * 0.052f + battWatts / 4000.0f;
  float amps = battWatts / volts;

  sendNum("system/0/Dc/Battery/Soc", sim.soc, 1);
  sendNum("system/0/Dc/Battery/Voltage", volts, 2);
  sendNum("system/0/Dc/Battery/Current", amps, 1);
  sendNum("system/0/Dc/Battery/Power", battWatts, 0);
  if (amps > 0) sendNull("system/0/Dc/Battery/TimeToGo");  // null while charging
  else sendNum("system/0/Dc/Battery/TimeToGo", sim.soc / 100.0f * 100.0f * 3600.0f / fmaxf(-amps, 0.5f), 0);
  sendf("battery/%d/ConsumedAmphours", SHUNT, "num", -(100.0f - sim.soc) * 1.0f, 1);

  sendNum("system/0/Dc/Pv/Power", driver + passenger, 0);
  sendf("solarcharger/%d/Yield/Power", MPPT_DRIVER, "num", driver, 0);
  sendf("solarcharger/%d/Yield/Power", MPPT_PASSENGER, "num", passenger, 0);
  sendf("solarcharger/%d/Pv/V", MPPT_DRIVER, "num", sim.mpptError ? 104.2f : 71.0f + jitter(0.8f), 1);
  sendf("solarcharger/%d/Pv/V", MPPT_PASSENGER, "num", 69.5f + jitter(0.8f), 1);
  sendf("solarcharger/%d/State", MPPT_DRIVER, "int", sim.mpptError ? 2 : 3);  // 2 Fault, 3 Bulk
  sendf("solarcharger/%d/State", MPPT_PASSENGER, "int", 3);
  sendf("solarcharger/%d/History/Daily/0/Yield", MPPT_DRIVER, "num", 0.84 + sim.tick * 0.00006, 2);
  sendf("solarcharger/%d/History/Daily/0/Yield", MPPT_PASSENGER, "num", 0.71 + sim.tick * 0.00005, 2);

  int source = sim.ac == Ac::Shore ? 3 : sim.ac == Ac::Generator ? 2 : 240;
  sendInt("system/0/Ac/ActiveIn/Source", source);
  if (sim.ac == Ac::Shore) sendNum("system/0/Ac/Grid/L1/Power", acIn, 0);
  else sendNull("system/0/Ac/Grid/L1/Power");
  if (sim.ac == Ac::Generator) sendNum("system/0/Ac/Genset/L1/Power", acIn, 0);
  else sendNull("system/0/Ac/Genset/L1/Power");
  sendNum("system/0/Ac/Consumption/L1/Power", loads, 0);
  if (sim.ac == Ac::None) sendf("vebus/%d/Ac/ActiveIn/L1/V", VEBUS, "num", 0, 1);
  else sendf("vebus/%d/Ac/ActiveIn/L1/V", VEBUS, "num", 120.4f + jitter(0.6f), 1);
  sendf("vebus/%d/Ac/Out/L1/V", VEBUS, "num", 120.1f + jitter(0.3f), 1);
  sendf("vebus/%d/Ac/Out/L1/I", VEBUS, "num", loads / 120.0f, 1);
  sendf("vebus/%d/Ac/Out/L1/F", VEBUS, "num", 60.0f + jitter(0.02f), 2);
  // 2 Fault, 3 Bulk (charging), 9 Inverting
  int vebus = sim.overload ? 2 : sim.ac == Ac::None ? 9 : 3;
  sendf("vebus/%d/State", VEBUS, "int", vebus);

  if (sim.tick % 5 == 1) sendTanks();
}

void onTimer(lv_timer_t*) {
  if (sim.stopped || sim.linkDown) return;
  sendLive();
}

const char* acName() { return sim.ac == Ac::Shore ? "shore" : sim.ac == Ac::Generator ? "generator" : "no AC input"; }

int onKey(void*, SDL_Event* e) {
  if (e->type != SDL_KEYDOWN || e->key.repeat) return 0;
  if (sim.stopped || sim.linkDown) {
    sim.stopped = sim.linkDown = false;
    printf("Simulator: data resumed\n");
    sendStatic();
    sendAlarms();
    sendTanks();
    return 0;
  }
  switch (e->key.keysym.sym) {
    case SDLK_1: sim.ac = Ac::Shore; break;
    case SDLK_2: sim.ac = Ac::Generator; break;
    case SDLK_3: sim.ac = Ac::None; break;
    case SDLK_a: sim.overload = !sim.overload; sendAlarms(); break;
    case SDLK_w: sim.battWarning = !sim.battWarning; sendAlarms(); break;
    case SDLK_e: sim.mpptError = !sim.mpptError; sendAlarms(); break;
    case SDLK_l: sim.lowSoc = !sim.lowSoc; break;
    case SDLK_t: sim.tankProblem = !sim.tankProblem; sendTanks(); break;
    case SDLK_x:
      sim.stopped = true;
      printf("Simulator: data stopped; STALE shows after 30 s. Any key resumes\n");
      return 0;
    case SDLK_c:
      sim.linkDown = true;
      printf("Simulator: connection lost (NO CONNECTION). Any key resumes\n");
      return 0;
    default: return 0;
  }
  printf("Simulator: %s, overload %s, battery warning %s, MPPT error %s, low battery %s, tank problem %s\n", acName(),
         sim.overload ? "on" : "off", sim.battWarning ? "on" : "off", sim.mpptError ? "on" : "off",
         sim.lowSoc ? "on" : "off", sim.tankProblem ? "on" : "off");
  return 0;
}

}  // namespace

// ---------- mqtt_link.h, simulated ----------

void mqtt_link_begin() {
  sendStatic();
  sendAlarms();
  sendTanks();
  sendLive();
  lv_timer_create(onTimer, 1000, nullptr);
  SDL_AddEventWatch(onKey, nullptr);
}

LinkStatus mqtt_link_status() {
  LinkStatus s;
  s.mode = LinkMode::Local;
  s.state = sim.linkDown ? LinkState::ConnectFailed : LinkState::Live;
  s.pathsSeen = s.pathsTotal = 31;
  return s;
}

void mqtt_link_status_text(char* buf, size_t len) {
  snprintf(buf, len, sim.linkDown ? "Simulated: connection lost" : "Simulated trailer");
}

// ---------- ota.h: no updates in the simulator ----------

static OtaStatus otaStatus = [] {
  OtaStatus s;
  s.state = OtaState::Off;
  snprintf(s.message, sizeof(s.message), "Not in the simulator");
  return s;
}();

void ota_begin() {}
void ota_loop() {}
OtaStatus ota_status() { return otaStatus; }
const char* ota_version() { return FW_VERSION; }
void ota_request_check() {}
void ota_request_install(bool) {}
bool ota_work_due() { return false; }
void ota_run() {}
