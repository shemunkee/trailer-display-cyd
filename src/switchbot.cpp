#include "switchbot.h"

#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <mbedtls/md.h>
#include <time.h>

#include <memory>

#include "switchbot_ca.h"
#include "switchbot_parse.h"

static constexpr const char* API = "https://api.switch-bot.com/v1.1/devices";
static constexpr uint32_t EVERY_MS = 60000;           // at most 5 requests a minute; SwitchBot allows 10000 a day
static constexpr uint32_t RETRY_MS = 30000;
static constexpr uint32_t REFUSED_MS = 5 * 60000;
static constexpr uint32_t RELIST_MS = 60 * 60000;     // look for new, renamed or removed sensors
static constexpr uint32_t CLOCK_WAIT_MS = 10000;
static constexpr uint32_t CLOCK_EVERY_MS = 12UL * 3600000;
static constexpr uint32_t HTTP_TIMEOUT_MS = 10000;
static constexpr int ANSWER_MAX = 12000;              // about 50 devices

static String token, key;
static SwitchbotStatus status;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool shown = false;
static volatile bool readNow = false;  // other sensors were chosen
static SwitchbotDevice list[SWITCHBOT_LIST_MAX];
static int listCount = 0;
static char chosen[SWITCHBOT_MAX][sizeof(SwitchbotDevice::id)];  // IDs, so renaming a sensor doesn't lose it

// Network task only
static bool listed = false;
static uint32_t listedAt = 0, triedAt = 0, waitMs = 0, clockAt = 0;  // waitMs 0 = never tried

template <typename F>
static void edit(F f) {
  portENTER_CRITICAL(&mux);
  f(status);
  portEXIT_CRITICAL(&mux);
}

SwitchbotStatus switchbot_status() {
  SwitchbotStatus s;
  portENTER_CRITICAL(&mux);
  s = status;
  portEXIT_CRITICAL(&mux);
  return s;
}

int switchbot_list(SwitchbotDevice* out, int max) {
  portENTER_CRITICAL(&mux);
  int n = min(listCount, max);
  for (int i = 0; i < n; i++) out[i] = list[i];
  portEXIT_CRITICAL(&mux);
  return n;
}

// The chosen sensors that are on the account, or the first ones if there are none.
// Keeps the readings of those already shown. Call inside edit().
static void applyChoice(SwitchbotStatus& s) {
  static SwitchbotSensor next[SWITCHBOT_MAX];  // not on the stack of whichever task this is
  int n = 0;
  auto add = [&](const SwitchbotDevice& d) {
    next[n] = SwitchbotSensor();
    for (int i = 0; i < s.count; i++)
      if (!strcmp(s.sensors[i].device.id, d.id)) next[n] = s.sensors[i];
    next[n++].device = d;
  };
  for (int c = 0; c < SWITCHBOT_MAX; c++)
    for (int i = 0; i < listCount && chosen[c][0]; i++)
      if (!strcmp(list[i].id, chosen[c])) {
        add(list[i]);
        break;
      }
  if (!n)
    for (int i = 0; i < listCount && n < SWITCHBOT_MAX; i++) add(list[i]);
  for (int i = 0; i < n; i++) s.sensors[i] = next[i];
  s.count = n;
}

// Saved with the display's own settings, not the setup values, so loading a config
// over USB keeps the choice
static constexpr const char* NVS_NS = "settings";
static constexpr const char* NVS_KEY = "sb_ids";

void switchbot_begin(const String& t, const String& k) {
  token = t;
  key = k;
  Preferences prefs;
  prefs.begin(NVS_NS, false);
  String ids = prefs.getString(NVS_KEY, "");
  prefs.end();
  int from = 0;
  for (int i = 0; i < SWITCHBOT_MAX && from < (int)ids.length(); i++) {
    int comma = ids.indexOf(',', from);
    if (comma < 0) comma = ids.length();
    strlcpy(chosen[i], ids.substring(from, comma).c_str(), sizeof(chosen[i]));
    from = comma + 1;
  }
}

void switchbot_choose(const SwitchbotDevice* devices, int count) {
  String ids;
  edit([&](SwitchbotStatus& s) {
    for (int i = 0; i < SWITCHBOT_MAX; i++) strlcpy(chosen[i], i < count ? devices[i].id : "", sizeof(chosen[i]));
    applyChoice(s);
  });
  for (int i = 0; i < count && i < SWITCHBOT_MAX; i++) ids += (i ? "," : "") + String(devices[i].id);
  Preferences prefs;
  prefs.begin(NVS_NS, false);
  prefs.putString(NVS_KEY, ids);
  prefs.end();
  readNow = true;
}

bool switchbot_configured() { return !token.isEmpty() && !key.isEmpty(); }

void switchbot_show(bool open) { shown = open; }

bool switchbot_due() { return shown && switchbot_configured() && (readNow || !waitMs || millis() - triedAt >= waitMs); }

static void finish(SwitchbotProblem p) {
  triedAt = millis();
  waitMs = p == SwitchbotProblem::None ? EVERY_MS : p == SwitchbotProblem::Refused ? REFUSED_MS : RETRY_MS;
  edit([&](SwitchbotStatus& s) {
    s.problem = p;
    if (p == SwitchbotProblem::None) s.readMs = triedAt | 1;
  });
}

void switchbot_no_wifi() {
  readNow = false;
  finish(SwitchbotProblem::NoWifi);
}

// SwitchBot wants the time in every request, and the board has no clock
static bool setClock() {
  if (clockAt && millis() - clockAt < CLOCK_EVERY_MS) return true;
  time_t before = time(nullptr);
  uint32_t start = millis();
  struct timeval zero = {0, 0};
  settimeofday(&zero, nullptr);  // so a new time can be told from the old one
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  while (time(nullptr) < 1700000000 && millis() - start < CLOCK_WAIT_MS && shown) delay(50);
  if (time(nullptr) >= 1700000000) {
    clockAt = millis() | 1;
    return true;
  }
  if (before >= 1700000000) {  // no answer: the old one is still close enough
    struct timeval old = {(time_t)(before + (millis() - start) / 1000), 0};
    settimeofday(&old, nullptr);
    return true;
  }
  return false;
}

static String sign(const String& text) {
  uint8_t mac[32];
  unsigned char out[48];
  size_t n = 0;
  mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t*)key.c_str(), key.length(),
                  (const uint8_t*)text.c_str(), text.length(), mac);
  mbedtls_base64_encode(out, sizeof(out), &n, mac, sizeof(mac));
  return String((const char*)out);
}

// The only request this file makes: a GET. Redirects aren't followed, so the key can't
// go anywhere else. Nothing about it is logged but the result.
static SwitchbotProblem get(HTTPClient& http, WiFiClientSecure& tls, const String& path, String& body) {
  for (int attempt = 0; attempt < 2; attempt++) {  // a kept connection may have been closed on us
    if (!http.begin(tls, API + path)) return SwitchbotProblem::NoAnswer;
    struct timeval now;
    gettimeofday(&now, nullptr);
    char t[16], nonce[33];
    snprintf(t, sizeof(t), "%llu", (unsigned long long)now.tv_sec * 1000 + now.tv_usec / 1000);
    for (int i = 0; i < 4; i++) snprintf(nonce + 8 * i, 9, "%08lx", (unsigned long)esp_random());
    http.addHeader("Authorization", token);
    http.addHeader("sign", sign(token + t + nonce));
    http.addHeader("t", t);
    http.addHeader("nonce", nonce);
    int code = http.GET();
    if (code == 200 && http.getSize() <= ANSWER_MAX) {
      body = http.getString();
      http.end();
      if (!body.isEmpty()) return SwitchbotProblem::None;
      code = 0;
    } else {
      http.end();
    }
    Serial.printf("SwitchBot: request failed (%d)\n", code);
    if (code == 401) return SwitchbotProblem::Refused;
    tls.stop();
    if (code > 0 || !shown) break;
  }
  return SwitchbotProblem::NoAnswer;
}

// The answer's "body" object, or false if SwitchBot reports a problem (statusCode isn't 100)
static bool answerBody(const String& json, const char*& start, const char*& end) {
  const char* p = json.c_str();
  const char *a, *b;
  float code = 0;
  if (!sb_next_object(p, a, b) || !sb_number(a, b, "statusCode", code) || code != 100) return false;
  p = sb_find(a, b, "body");
  return p && *p == '{' && sb_next_object(p, start, end);
}

static SwitchbotProblem listSensors(HTTPClient& http, WiFiClientSecure& tls) {
  String json;
  SwitchbotProblem p = get(http, tls, "", json);
  if (p != SwitchbotProblem::None) return p;
  const char *start, *end, *a, *b;
  if (!answerBody(json, start, end)) return SwitchbotProblem::NoAnswer;
  const char* at = sb_find(start, end, "deviceList");
  if (!at || *at != '[') return SwitchbotProblem::NoAnswer;
  at++;
  std::unique_ptr<SwitchbotDevice[]> found(new SwitchbotDevice[SWITCHBOT_LIST_MAX]);
  int n = 0;
  while (n < SWITCHBOT_LIST_MAX && sb_next_object(at, a, b)) {
    SwitchbotDevice& d = found[n];
    char type[32], id[sizeof(d.id) + 1];
    if (!sb_text(a, b, "deviceType", type, sizeof(type)) || !(strstr(type, "Meter") || strstr(type, "IOSensor"))) continue;
    // It goes into a web address, so only what an ID is made of
    if (!sb_text(a, b, "deviceId", id, sizeof(id)) || !id[0] || strlen(id) >= sizeof(d.id) ||
        strspn(id, "0123456789ABCDEFabcdef") != strlen(id)) continue;
    strlcpy(d.id, id, sizeof(d.id));
    sb_text(a, b, "deviceName", d.name, sizeof(d.name));
    n++;
  }
  edit([&](SwitchbotStatus& s) {
    for (int i = 0; i < n; i++) list[i] = found[i];
    listCount = n;
    applyChoice(s);
  });
  listed = true;
  listedAt = millis();
  Serial.printf("SwitchBot: %d thermometers on the account\n", n);
  return n ? SwitchbotProblem::None : SwitchbotProblem::NoSensors;
}

static SwitchbotProblem readAll() {
  if (!setClock()) {
    Serial.println("SwitchBot: couldn't get the time");
    return SwitchbotProblem::NoAnswer;
  }
  WiFiClientSecure tls;
  HTTPClient http;
  tls.setCACert(SWITCHBOT_CA);
  tls.setHandshakeTimeout(15);
  http.setReuse(true);  // one secure connection for all of them
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setUserAgent("cyd-victron-display");
  if (!listed || millis() - listedAt >= RELIST_MS) {
    SwitchbotProblem p = listSensors(http, tls);
    if (p != SwitchbotProblem::None) return p;
  }
  int answered = 0, asked = 0;
  for (int i = 0; i < SWITCHBOT_MAX && shown && !readNow; i++) {
    SwitchbotStatus now = switchbot_status();
    if (i >= now.count) break;
    SwitchbotSensor r;
    r.device = now.sensors[i].device;
    asked++;
    String json;
    SwitchbotProblem p = get(http, tls, String("/") + r.device.id + "/status", json);
    if (p != SwitchbotProblem::None) return p;
    const char *a, *b;
    float battery;
    if (answerBody(json, a, b) && sb_number(a, b, "temperature", r.tempC)) {
      answered++;
      sb_number(a, b, "humidity", r.humidity);
      if (sb_number(a, b, "battery", battery) && battery >= 0 && battery <= 100) r.battery = (int8_t)battery;
    }
    edit([&](SwitchbotStatus& s) {  // unless another choice moved it meanwhile
      if (i < s.count && !strcmp(s.sensors[i].device.id, r.device.id)) s.sensors[i] = r;
    });
  }
  Serial.printf("SwitchBot: %d of %d sensors answered\n", answered, asked);
  if (!asked) return SwitchbotProblem::NoSensors;
  return answered ? SwitchbotProblem::None : SwitchbotProblem::NoAnswer;
}

void switchbot_run() {
  uint32_t start = millis();
  readNow = false;
  Serial.printf("SwitchBot: reading (heap %u free, largest block %u)\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMaxAllocHeap());
  SwitchbotProblem p = readAll();
  Serial.printf("SwitchBot: took %u ms, stack %u bytes spare\n", (unsigned)(millis() - start),
                (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  if (!shown || readNow) return;  // cut short by leaving the page, the screen going off or a new choice; still due
  finish(p);
}
