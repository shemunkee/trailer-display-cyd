#include "switchbot.h"

#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <mbedtls/md.h>
#include <time.h>

#include "switchbot_ca.h"
#include "switchbot_parse.h"

static constexpr const char* API = "https://api.switch-bot.com/v1.1/devices";
static constexpr uint32_t EVERY_MS = 60000;           // at most 5 requests a minute; SwitchBot allows 10000 a day
static constexpr uint32_t RETRY_MS = 30000;
static constexpr uint32_t REFUSED_MS = 5 * 60000;
static constexpr uint32_t RELIST_MS = 10 * 60000;     // look again for sensors that weren't on the account
static constexpr uint32_t CLOCK_WAIT_MS = 10000;
static constexpr uint32_t CLOCK_EVERY_MS = 12UL * 3600000;
static constexpr uint32_t HTTP_TIMEOUT_MS = 10000;
static constexpr int ANSWER_MAX = 12000;              // about 50 devices

static String token, key;
static bool chosen = false;  // the config names the sensors
static SwitchbotStatus status;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool shown = false;

// Network task only
static char ids[SWITCHBOT_MAX][20];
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

void switchbot_begin(const String& t, const String& k, const String& names) {
  token = t;
  key = k;
  int from = 0;
  while (from < (int)names.length() && status.count < SWITCHBOT_MAX) {
    int comma = names.indexOf(',', from);
    if (comma < 0) comma = names.length();
    String n = names.substring(from, comma);
    n.trim();
    if (!n.isEmpty()) strlcpy(status.sensors[status.count++].name, n.c_str(), sizeof(status.sensors[0].name));
    from = comma + 1;
  }
  chosen = status.count > 0;
}

bool switchbot_configured() { return !token.isEmpty() && !key.isEmpty(); }

void switchbot_show(bool open) { shown = open; }

bool switchbot_due() { return shown && switchbot_configured() && (!waitMs || millis() - triedAt >= waitMs); }

static void finish(SwitchbotProblem p) {
  triedAt = millis();
  waitMs = p == SwitchbotProblem::None ? EVERY_MS : p == SwitchbotProblem::Refused ? REFUSED_MS : RETRY_MS;
  edit([&](SwitchbotStatus& s) {
    s.problem = p;
    if (p == SwitchbotProblem::None) s.readMs = triedAt | 1;
  });
}

void switchbot_no_wifi() { finish(SwitchbotProblem::NoWifi); }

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

// Finds each sensor's ID by its name, or takes the first thermometers if none were named
static SwitchbotProblem listSensors(HTTPClient& http, WiFiClientSecure& tls) {
  String json;
  SwitchbotProblem p = get(http, tls, "", json);
  if (p != SwitchbotProblem::None) return p;
  const char *start, *end, *a, *b;
  if (!answerBody(json, start, end)) return SwitchbotProblem::NoAnswer;
  const char* at = sb_find(start, end, "deviceList");
  if (!at || *at != '[') return SwitchbotProblem::NoAnswer;
  at++;
  SwitchbotStatus next = switchbot_status();
  if (!chosen) next.count = 0;
  memset(ids, 0, sizeof(ids));
  int found = 0;
  while (sb_next_object(at, a, b)) {
    char id[sizeof(ids[0])], name[40], type[32];
    if (!sb_text(a, b, "deviceId", id, sizeof(id)) || !sb_text(a, b, "deviceName", name, sizeof(name))) continue;
    // It goes into a web address, so only what an ID is made of
    if (!id[0] || strspn(id, "0123456789ABCDEFabcdef") != strlen(id)) continue;
    int slot = -1;
    if (chosen) {
      for (int i = 0; i < next.count && slot < 0; i++)
        if (!ids[i][0] && !strcasecmp(next.sensors[i].name, name)) slot = i;
    } else if (next.count < SWITCHBOT_MAX && sb_text(a, b, "deviceType", type, sizeof(type)) &&
               (strstr(type, "Meter") || strstr(type, "IOSensor"))) {
      slot = next.count++;
      next.sensors[slot] = SwitchbotSensor();
      sb_text(a, b, "deviceName", next.sensors[slot].name, sizeof(next.sensors[slot].name));
    }
    if (slot < 0) continue;
    strlcpy(ids[slot], id, sizeof(ids[slot]));
    found++;
  }
  edit([&](SwitchbotStatus& s) {
    s.count = next.count;
    for (int i = 0; i < SWITCHBOT_MAX; i++) s.sensors[i] = next.sensors[i];
  });
  listed = true;
  listedAt = millis();
  Serial.printf("SwitchBot: %d of %d sensors found on the account\n", found, next.count);
  return found ? SwitchbotProblem::None : SwitchbotProblem::NoSensors;
}

static bool anyMissing() {
  int count = switchbot_status().count;
  for (int i = 0; i < count; i++)
    if (!ids[i][0]) return true;
  return !count;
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
  if (!listed || (anyMissing() && millis() - listedAt >= RELIST_MS)) {
    SwitchbotProblem p = listSensors(http, tls);
    if (p != SwitchbotProblem::None) return p;
  }
  int count = switchbot_status().count, answered = 0, asked = 0;
  for (int i = 0; i < count && shown; i++) {
    SwitchbotSensor r;
    if (ids[i][0]) {
      asked++;
      String json;
      SwitchbotProblem p = get(http, tls, String("/") + ids[i] + "/status", json);
      if (p != SwitchbotProblem::None) return p;
      const char *a, *b;
      float battery;
      if (answerBody(json, a, b) && sb_number(a, b, "temperature", r.tempC)) {
        answered++;
        sb_number(a, b, "humidity", r.humidity);
        if (sb_number(a, b, "battery", battery) && battery >= 0 && battery <= 100) r.battery = (int8_t)battery;
      }
    }
    edit([&](SwitchbotStatus& s) {
      s.sensors[i].tempC = r.tempC;
      s.sensors[i].humidity = r.humidity;
      s.sensors[i].battery = r.battery;
    });
  }
  Serial.printf("SwitchBot: %d of %d sensors answered\n", answered, asked);
  if (!asked) return SwitchbotProblem::NoSensors;
  return answered ? SwitchbotProblem::None : SwitchbotProblem::NoAnswer;
}

void switchbot_run() {
  uint32_t start = millis();
  Serial.printf("SwitchBot: reading (heap %u free, largest block %u)\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMaxAllocHeap());
  SwitchbotProblem p = readAll();
  Serial.printf("SwitchBot: took %u ms, stack %u bytes spare\n", (unsigned)(millis() - start),
                (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  if (!shown) return;  // cut short by leaving the page or the screen going off; still due next time
  finish(p);
}
