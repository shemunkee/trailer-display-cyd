#include "shelly.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <mdns.h>

#include <new>

#include "switchbot_parse.h"

static constexpr uint32_t READ_MS = 3000;
static constexpr uint32_t OFFLINE_MS = 15000;      // between tries of one that doesn't answer
static constexpr uint32_t TAP_MAX_MS = 10000;      // a tap that can't be sent by then is dropped
static constexpr uint32_t SEARCH_MS = 5 * 60000;   // for new ones
static constexpr uint32_t RESEARCH_MS = 30000;     // when there are none, or one is missing (new address?)
static constexpr uint32_t MDNS_MS = 2000;
static constexpr int32_t CONNECT_MS = 1500;
static constexpr uint16_t ANSWER_WAIT_MS = 2500;
static constexpr int ANSWER_MAX = 8000;
static constexpr int CHANNELS_MAX = 4;             // switches in one device
static constexpr int FOUND_MAX = 16;

struct Entry {
  ShellySwitch pub;
  char host[33] = "";
  IPAddress ip;
  uint16_t port = 80;
  uint8_t gen = 2, channel = 0;
  int8_t want = -1;  // what a tap asked for, -1 = nothing
  uint32_t wantAt = 0;
  uint32_t nextAt = 0;
};

// Only the network task adds and moves entries; the UI sets want. Both under mux.
static Entry* entries = nullptr;  // made when the page first opens: the board's fixed memory is full
static int count = 0;
static uint16_t lastId = 0;
static bool searched = false;
static uint32_t readMs = 0;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool shown = false;
static uint32_t searchedAt = 0;  // network task only

static bool reached(uint32_t t) { return (int32_t)(millis() - t) >= 0; }
static bool tapWaiting(const Entry& e) { return e.want >= 0 && millis() - e.wantAt < TAP_MAX_MS; }

void shelly_show(bool open) {
  if (open && !entries) entries = new (std::nothrow) Entry[SHELLY_MAX];
  shown = open && entries;
}

ShellyStatus shelly_status() {
  ShellyStatus s;
  portENTER_CRITICAL(&mux);
  s.count = count;
  s.searched = searched;
  s.readMs = readMs;
  for (int i = 0; i < count; i++) {
    s.switches[i] = entries[i].pub;
    s.switches[i].busy = tapWaiting(entries[i]);
  }
  portEXIT_CRITICAL(&mux);
  return s;
}

void shelly_set(uint16_t id, bool on) {
  portENTER_CRITICAL(&mux);
  for (int i = 0; i < count; i++)
    if (entries[i].pub.id == id) {
      entries[i].want = on;
      entries[i].wantAt = millis();
    }
  portEXIT_CRITICAL(&mux);
}

static bool searchDue() {
  if (!searched) return true;
  bool missing = count == 0;
  for (int i = 0; i < count; i++) missing |= entries[i].pub.state == ShellyState::Offline;
  return millis() - searchedAt >= (missing ? RESEARCH_MS : SEARCH_MS);
}

// The one to do next: taps first, then whichever has waited longest; -1 = none
static int nextEntry(bool& tap) {
  int best = -1;
  tap = false;
  portENTER_CRITICAL(&mux);
  for (int i = 0; i < count && !tap; i++) {
    if (entries[i].want >= 0 && !tapWaiting(entries[i])) entries[i].want = -1;  // too late: never switch by surprise
    if (entries[i].want >= 0) {
      best = i;
      tap = true;
    } else if (shown && reached(entries[i].nextAt) &&
               (best < 0 || (int32_t)(entries[i].nextAt - entries[best].nextAt) < 0)) {
      best = i;
    }
  }
  portEXIT_CRITICAL(&mux);
  return best;
}

bool shelly_due() {
  bool tap;
  return nextEntry(tap) >= 0 || (shown && searchDue());
}

// ---------- requests ----------

// 200 with an answer, another HTTP code, or 0 and below when it can't be reached.
// Redirects aren't followed, so this only ever talks to the device that was found.
static int get(const IPAddress& ip, uint16_t port, const String& path, String& body) {
  WiFiClient net;
  HTTPClient http;
  http.setReuse(false);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  http.setConnectTimeout(CONNECT_MS);
  http.setTimeout(ANSWER_WAIT_MS);
  if (!http.begin(net, "http://" + ip.toString() + ":" + String(port) + path)) return 0;
  int code = http.GET();
  if (code == 200) {
    if (http.getSize() > ANSWER_MAX) code = 0;
    else body = http.getString();
    if (body.isEmpty()) code = 0;
  }
  http.end();
  return code;
}

static bool object(const String& json, const char*& a, const char*& b) {
  const char* p = json.c_str();
  return sb_next_object(p, a, b);
}

// The nth object of an array inside the object at a
static bool item(const char*& a, const char*& b, const char* key, int n) {
  const char* p = sb_find(a, b, key);
  if (!p || *p != '[') return false;
  p++;
  do
    if (!sb_next_object(p, a, b)) return false;
  while (n--);
  return true;
}

static bool isTrue(const char* a, const char* b, const char* key) {
  char v[6];
  return sb_text(a, b, key, v, sizeof(v)) && !strcmp(v, "true");
}

static int readState(const Entry& e, ShellySwitch& s) {
  String json;
  const char *a, *b;
  s.watts = NAN;
  s.fault = false;
  int code = get(e.ip, e.port, e.gen == 1 ? String("/status") : "/rpc/Switch.GetStatus?id=" + String(e.channel), json);
  if (code != 200) return code;
  char on[6];
  if (!object(json, a, b)) return 0;
  if (e.gen == 1) {
    const char *ma = a, *mb = b;
    if (item(ma, mb, "meters", e.channel)) sb_number(ma, mb, "power", s.watts);
    if (!item(a, b, "relays", e.channel) || !sb_text(a, b, "ison", on, sizeof(on))) return 0;
    s.fault = isTrue(a, b, "overpower");
  } else {
    if (!sb_text(a, b, "output", on, sizeof(on))) return 0;
    sb_number(a, b, "apower", s.watts);
    const char* err = sb_find(a, b, "errors");
    if (err && *err == '[') {
      err++;
      while (*err == ' ') err++;
      s.fault = *err != ']';
    }
  }
  s.state = !strcmp(on, "true") ? ShellyState::On : ShellyState::Off;
  return code;
}

// Says which state it wants, never "toggle", so doing it twice does no harm
static int sendTap(const Entry& e, bool on) {
  String json;
  String path = e.gen == 1 ? "/relay/" + String(e.channel) + "?turn=" + (on ? "on" : "off")
                           : "/rpc/Switch.Set?id=" + String(e.channel) + "&on=" + (on ? "true" : "false");
  return get(e.ip, e.port, path, json);
}

static void handle(int i, bool tap) {
  const Entry e = entries[i];
  ShellySwitch s = e.pub;
  int code = 200;
  if (tap) {
    code = sendTap(e, e.want == 1);
    Serial.printf("Shelly: switch %u %s: %s\n", e.pub.id, e.want == 1 ? "on" : "off", code == 200 ? "done" : "failed");
  }
  if (code == 200) code = readState(e, s);
  if (code == 401) s.state = ShellyState::Locked;
  else if (code != 200) s.state = ShellyState::Offline;
  if (code != 200) s.watts = NAN, s.fault = false;
  portENTER_CRITICAL(&mux);
  Entry& now = entries[i];
  now.pub.state = s.state;
  now.pub.watts = s.watts;
  now.pub.fault = s.fault;
  if (tap && now.wantAt == e.wantAt) now.want = -1;
  now.nextAt = millis() + (code != 200 ? OFFLINE_MS : tap ? 1000 : READ_MS);  // the watts settle after a switch
  if (code == 200) readMs = millis() | 1;
  portEXIT_CRITICAL(&mux);
}

// ---------- finding them ----------

struct Found {
  char host[33];
  IPAddress ip;
  uint16_t port;
};

static void query(const char* service, Found* found, int& n) {
  mdns_result_t* results = nullptr;
  if (mdns_query_ptr(service, "_tcp", MDNS_MS, FOUND_MAX, &results) != ESP_OK) return;
  for (mdns_result_t* r = results; r && n < FOUND_MAX; r = r->next) {
    if (!r->hostname || strncasecmp(r->hostname, "shelly", 6)) continue;
    mdns_ip_addr_t* a = r->addr;
    while (a && a->addr.type != ESP_IPADDR_TYPE_V4) a = a->next;
    bool known = !a;
    for (int i = 0; i < n; i++) known |= !strncasecmp(found[i].host, r->hostname, sizeof(found[i].host) - 1);
    if (known) continue;
    strlcpy(found[n].host, r->hostname, sizeof(found[n].host));
    found[n].ip = IPAddress(a->addr.u_addr.ip4.addr);
    found[n].port = r->port ? r->port : 80;
    n++;
  }
  mdns_query_results_free(results);
}

static void add(Entry& e, const char* name) {
  strlcpy(e.pub.name, name, sizeof(e.pub.name));
  int at = 0;
  portENTER_CRITICAL(&mux);
  if (count < SHELLY_MAX) {
    while (at < count && strcasecmp(entries[at].pub.name, e.pub.name) <= 0) at++;
    for (int i = count; i > at; i--) entries[i] = entries[i - 1];
    e.pub.id = ++lastId;
    e.nextAt = millis();
    entries[at] = e;
    count++;
  }
  portEXIT_CRITICAL(&mux);
}

// "Porch", or "Porch 2" for the second switch of a device whose switches have no names
static void nameFor(char* out, size_t len, const char* own, const char* device, const char* host, int channel, bool several) {
  if (own[0]) {
    strlcpy(out, own, len);
    return;
  }
  char base[SHELLY_NAME_MAX - 1];
  strlcpy(base, device[0] ? device : host, sizeof(base));
  if (several) snprintf(out, len, "%s %d", base, channel + 1);
  else strlcpy(out, base, len);
}

// The name in the object at a. The fonts only have plain letters: a phone's curly
// apostrophe becomes a straight one, and anything else they lack is left out.
static void plainName(const char* a, const char* b, char (&out)[SHELLY_NAME_MAX + 1]) {
  sb_text(a, b, "name", out, sizeof(out));
  char* to = out;
  for (const char* p = out; *p; p++) {
    if (!strncmp(p, "\xE2\x80\x98", 3) || !strncmp(p, "\xE2\x80\x99", 3)) *to++ = '\'', p += 2;
    else if (*p >= ' ' && *p < 127) *to++ = *p;
  }
  *to = 0;
}

// Asks a new device what it is and adds its switches. Sensors and the like have none.
static void addDevice(const Found& f) {
  String json;
  const char *a, *b;
  if (get(f.ip, f.port, "/shelly", json) != 200 || !object(json, a, b)) return;  // asked again at the next search
  Entry e;
  strlcpy(e.host, f.host, sizeof(e.host));
  e.ip = f.ip;
  e.port = f.port;
  float gen = 1;
  sb_number(a, b, "gen", gen);
  e.gen = gen >= 2 ? 2 : 1;
  char device[SHELLY_NAME_MAX + 1], own[CHANNELS_MAX][SHELLY_NAME_MAX + 1], name[SHELLY_NAME_MAX + 1];
  plainName(a, b, device);
  int n = 0;
  if (isTrue(a, b, e.gen == 1 ? "auth" : "auth_en")) {
    e.pub.state = ShellyState::Locked;
    own[n++][0] = 0;
  } else if (e.gen == 1) {
    if (get(f.ip, f.port, "/settings", json) != 200 || !object(json, a, b)) return;
    char mode[8];
    plainName(a, b, device);
    if (sb_text(a, b, "mode", mode, sizeof(mode)) && !strcmp(mode, "roller")) return;  // moves a blind or awning
    for (; n < CHANNELS_MAX; n++) {
      const char *ra = a, *rb = b;
      if (!item(ra, rb, "relays", n)) break;
      plainName(ra, rb, own[n]);
    }
  } else {
    for (; n < CHANNELS_MAX; n++) {
      int code = get(f.ip, f.port, "/rpc/Switch.GetConfig?id=" + String(n), json);
      if (code <= 0) return;
      if (code != 200 || !object(json, a, b)) break;
      plainName(a, b, own[n]);
    }
  }
  for (int c = 0; c < n; c++) {
    e.channel = c;
    nameFor(name, sizeof(name), own[c], device, f.host, c, n > 1);
    add(e, name);
  }
}

static void search() {
  Found found[FOUND_MAX];
  int n = 0;
  query("_shelly", found, n);  // the newer ones
  query("_http", found, n);    // the first generation only says this
  for (int f = 0; f < n; f++) {
    bool known = false;
    portENTER_CRITICAL(&mux);
    for (int i = 0; i < count; i++)
      if (!strcasecmp(entries[i].host, found[f].host)) {
        known = true;
        if (entries[i].ip != found[f].ip) entries[i].nextAt = millis();
        entries[i].ip = found[f].ip;
        entries[i].port = found[f].port;
      }
    portEXIT_CRITICAL(&mux);
    if (!known && count < SHELLY_MAX) addDevice(found[f]);
  }
  searched = true;
  searchedAt = millis();
  Serial.printf("Shelly: %d devices answered, %d switches (heap %u free, largest block %u, stack %u bytes spare)\n", n, count,
                (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap(), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
}

void shelly_run() {
  bool tap;
  int i = nextEntry(tap);
  if (i >= 0 && tap) handle(i, true);
  else if (shown && searchDue()) search();
  else if (i >= 0) handle(i, false);
}
