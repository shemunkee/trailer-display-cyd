#include "mqtt_link.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_random.h>

#include "net_config.h"
#include "ota.h"
#include "shelly.h"
#include "switchbot.h"
#include "venus_ca.h"
#include "victron_data.h"

static constexpr uint32_t JOIN_TIMEOUT_MS = 15000;    // SPEC 5.3
static constexpr uint32_t REJOIN_TIMEOUT_MS = 6000;   // same access point as last time, before a full scan
static constexpr uint32_t WAKE_MAX_MS = 30000;
static constexpr uint32_t SHELLY_FIRST_MS = 8000;     // a search and a first reading
static constexpr uint32_t DISCOVERY_MS = 10000;
static constexpr uint32_t MDNS_TIMEOUT_MS = 2000;   // venus.local lookup
static constexpr int32_t PROBE_TIMEOUT_MS = 3000;   // is the Cerbo broker answering?
static constexpr uint32_t KEEPALIVE_MS = 30000;       // broker timeout is 60 s
static constexpr uint32_t SILENT_MS = 30000;         // SPEC 5.6
static constexpr uint32_t RETRY_MIN_MS = 5000;
static constexpr uint32_t RETRY_MAX_MS = 60000;
static constexpr uint32_t REJECTED_WAIT_MS = 5 * 60000;  // cloud only, after VRM refuses the login (SPEC 5.3)
static constexpr uint32_t UNSEEN_REPORT_MS = 60000;
static constexpr uint32_t RESCAN_MS = 120000;           // SPEC 5.3 step 3
static constexpr uint32_t RESCAN_MAX_MS = 30 * 60000;   // cap after repeated local failures
static constexpr uint16_t CLOUD_PORT = 8883;
static constexpr unsigned long TLS_HANDSHAKE_S = 15;

// SPEC 5.5 paths, relative to N/<portalId>/. Unverified until checklist item 5.
static const char* const PATHS[] = {
    "system/0/Dc/Battery/Soc",
    "system/0/Dc/Battery/Voltage",
    "system/0/Dc/Battery/Current",
    "system/0/Dc/Battery/Power",
    "battery/+/ConsumedAmphours",
    "system/0/Dc/Pv/Power",
    "solarcharger/+/CustomName",
    "solarcharger/+/Yield/Power",
    "solarcharger/+/Pv/V",
    "solarcharger/+/State",
    "solarcharger/+/History/Daily/0/Yield",
    "system/0/Ac/ActiveIn/Source",
    "system/0/Ac/Grid/L1/Power",
    "system/0/Ac/Genset/L1/Power",
    "system/0/Ac/Consumption/L1/Power",
    "system/0/Dc/System/Power",
    "vebus/+/Ac/ActiveIn/L1/V",
    "vebus/+/Ac/Out/L1/V",
    "vebus/+/Ac/Out/L1/I",
    "vebus/+/Ac/Out/L1/F",
    "vebus/+/Ac/ActiveIn/CurrentLimit",
    "vebus/+/State",
    "vebus/+/Alarms/#",
    "battery/+/Alarms/#",
    "solarcharger/+/ErrorCode",
    // Tanks (SPEC 5.5): Mopeka LPG sensors; instance not known ahead, one-level wildcard only
    "tank/+/Level",
    "tank/+/Remaining",
    "tank/+/Capacity",
    "tank/+/CustomName",
    "tank/+/FluidType",
    "tank/+/Status",
};
static constexpr int PATH_COUNT = sizeof(PATHS) / sizeof(PATHS[0]);

static NetConfig cfg;
static WiFiClient plainNet;
static WiFiClientSecure tlsNet;
static PubSubClient mqtt;
static SemaphoreHandle_t lock;
static LinkStatus status;
static bool seen[PATH_COUNT];

static LinkMode mode = LinkMode::None;
static LinkMode lastGood = LinkMode::Local;  // what worked last is tried first; the Cerbo directly after a start
static String portalId;     // the one in use this session
static String discoveredId;
static String cloudHost;
static bool cloudRejected = false;  // VRM refused the last login
static uint32_t cloudRejectedAt = 0;
static uint32_t lastKeepalive = 0, lastUnseenReport = 0;
static uint32_t lastRescan = 0;
static uint8_t localFailStreak = 0;  // Cerbo answered the probe but local didn't connect
static bool mdnsStarted = false;
static IPAddress cerboIp;
static int32_t lastChannel = 0;  // where the WiFi was last joined, 0 = not yet
static uint8_t lastBssid[6];
static uint32_t subscribedAt = 0;
static uint32_t heardAt = 0;  // last message of any kind, or when we subscribed
static bool firstPublish = false;  // the full publish after subscribing hasn't finished yet

// Set by the UI task, read by the network task
static TaskHandle_t task = nullptr;
static volatile bool asleep = false, waking = false;
static volatile uint32_t wakeAt = 0, wakes = 0;

// ---------- status, shared with the UI task ----------

static void setState(LinkState s, int rc = 0) {
  xSemaphoreTake(lock, portMAX_DELAY);
  status.mode = mode;
  status.state = s;
  status.mqttRc = rc;
  xSemaphoreGive(lock);
}

LinkStatus mqtt_link_status() {
  LinkStatus s;
  if (!lock) return s;
  xSemaphoreTake(lock, portMAX_DELAY);
  s = status;
  xSemaphoreGive(lock);
  return s;
}

// Short status for the Settings Data source row; the mode (Local/Cloud) is shown separately
void mqtt_link_status_text(char* buf, size_t len) {
  LinkStatus s = mqtt_link_status();
  bool cloud = s.mode == LinkMode::Cloud;
  switch (s.state) {
    case LinkState::Off: snprintf(buf, len, "Off"); break;
    case LinkState::NoNetwork: snprintf(buf, len, "No WiFi saved in setup"); break;
    case LinkState::Scanning: snprintf(buf, len, "Looking for WiFi"); break;
    case LinkState::NetworkMissing: snprintf(buf, len, "Saved WiFi not in range"); break;
    case LinkState::Joining: snprintf(buf, len, "Joining WiFi"); break;
    case LinkState::JoinFailed: snprintf(buf, len, "Couldn't join WiFi"); break;
    case LinkState::CerboNotFound: snprintf(buf, len, "Cerbo not found on WiFi"); break;
    case LinkState::WrongCerbo: snprintf(buf, len, "Different Cerbo found (portal ID)"); break;
    case LinkState::Connecting: snprintf(buf, len, "Connecting"); break;
    case LinkState::LoginRejected: snprintf(buf, len, cloud ? "VRM token rejected" : "GX login rejected"); break;
    case LinkState::ConnectFailed:
      snprintf(buf, len, "%s not reachable (%d)", cloud ? "VRM broker" : "Cerbo broker", s.mqttRc);
      break;
    case LinkState::FindingPortal: snprintf(buf, len, "Finding portal ID"); break;
    case LinkState::NoPortal: snprintf(buf, len, "Portal ID missing in setup"); break;
    case LinkState::Loading:
      if (s.silent) {
        snprintf(buf, len, cloud ? "VRM is on, trailer offline" : "Cerbo sends no data");
        break;
      }
      snprintf(buf, len, "Loading, %u/%u paths", s.pathsSeen, s.pathsTotal); break;
    case LinkState::Live: snprintf(buf, len, "Live, %u/%u paths", s.pathsSeen, s.pathsTotal); break;
  }
}

// ---------- sleep and wake, from the UI task ----------

void mqtt_link_sleep() {
  if (!task) return;
  asleep = true;
  switchbot_show(false);
  shelly_show(false);
  xTaskNotifyGive(task);
}

void mqtt_link_wake() {
  if (!task) return;
  wakeAt = millis();
  wakes = wakes + 1;
  waking = true;
  asleep = false;
  xTaskNotifyGive(task);
}

void mqtt_link_nudge() {
  if (task) xTaskNotifyGive(task);
}

bool mqtt_link_waking() { return waking && millis() - wakeAt < WAKE_MAX_MS; }

static bool screenAwake() { return !asleep; }

// ---------- helpers ----------

// MQTT filter match: '+' is one level, '#' is the rest
static bool matches(const char* filter, const char* topic) {
  while (*filter) {
    if (*filter == '#') return true;
    if (*filter == '+') {
      while (*topic && *topic != '/') topic++;
      filter++;
    } else {
      if (*filter != *topic) return false;
      filter++;
      topic++;
    }
  }
  return *topic == 0;
}

// Topics in logs show <id> instead of the portal ID (SPEC 7)
static String masked(const String& topic) {
  String t = topic;
  if (!portalId.isEmpty()) t.replace(portalId, "<id>");
  if (!discoveredId.isEmpty()) t.replace(discoveredId, "<id>");
  return t;
}

// VRM picks the broker from the portal ID: sum of its lowercase characters mod 128 (SPEC 5.2)
static String brokerFor(String id) {
  id.toLowerCase();
  uint32_t sum = 0;
  for (unsigned int i = 0; i < id.length(); i++) sum += (uint8_t)id[i];
  return "mqtt" + String(sum % 128) + ".victronenergy.com";
}

static bool cloudConfigured() {
  return !cfg.wifiSsid.isEmpty() && !cfg.portalId.isEmpty() && !cfg.vrmUser.isEmpty() && !cfg.vrmToken.isEmpty();
}

// Read only (SPEC 5.4, 7): the only publish path, and it refuses anything but R/
static bool publishRead(const String& topic, const char* payload) {
  if (!topic.startsWith("R/")) {
    Serial.printf("MQTT: blocked publish to %s (read only)\n", masked(topic).c_str());
    return false;
  }
  return mqtt.publish(topic.c_str(), payload);
}

// First keepalive is empty so the Cerbo sends everything once; later ones skip that
static void sendKeepalive(bool full) {
  publishRead("R/" + portalId + "/keepalive", full ? "" : "{\"keepalive-options\":[\"suppress-republish\"]}");
  lastKeepalive = millis();
  xSemaphoreTake(lock, portMAX_DELAY);
  status.lastKeepaliveMs = lastKeepalive;
  xSemaphoreGive(lock);
}

// After a full publish, list what's missing (or say all arrived); later, only
// repeat the list while something is still missing
static void reportUnseen(bool afterFullPublish) {
  int missing = 0;
  for (int i = 0; i < PATH_COUNT; i++)
    if (!seen[i]) {
      if (!missing++) Serial.println("MQTT: paths with no data yet:");
      Serial.printf("  %s\n", PATHS[i]);
    }
  if (!missing && afterFullPublish) Serial.println("MQTT: all paths have data");
  lastUnseenReport = millis();
}

static void setSilent(bool on) {
  xSemaphoreTake(lock, portMAX_DELAY);
  status.silent = on;
  xSemaphoreGive(lock);
}

// Ask the Cerbo for everything. Values only count as live once it has answered in full
// (full_publish_completed), so anything old the broker still holds doesn't.
static void requestAll() {
  memset(seen, 0, sizeof(seen));
  subscribedAt = millis();
  firstPublish = true;
  xSemaphoreTake(lock, portMAX_DELAY);
  status.pathsSeen = 0;
  status.pathsTotal = PATH_COUNT;
  xSemaphoreGive(lock);
  setState(LinkState::Loading);
  sendKeepalive(true);
}

static void noteLiveData() {
  xSemaphoreTake(lock, portMAX_DELAY);
  status.lastDataMs = millis() | 1;
  status.silent = false;
  xSemaphoreGive(lock);
}

// Connected but nothing arriving: the trailer is offline. Keep asking for everything, so
// all values refresh, not just the changed ones, once it's back.
static void keepAlive() {
  if (!status.silent && millis() - heardAt > SILENT_MS) {  // only this task writes it
    Serial.printf("%s: connected, but no data from the Cerbo\n", mode == LinkMode::Cloud ? "Cloud" : "Local");
    setSilent(true);
    waking = false;
  }
  if (millis() - lastKeepalive <= KEEPALIVE_MS) return;
  if (status.silent || firstPublish) requestAll();
  else sendKeepalive(false);
}

// After the first full publish: whatever wasn't in it is gone from the Cerbo, so an
// old value (or alarm) from before the WiFi was off can't pass for a live one
static void forgetMissing() {
  victron_data_forget_before(subscribedAt);
  for (int i = 0; i < PATH_COUNT; i++) {
    if (seen[i] || strchr(PATHS[i], '#')) continue;
    if (!strncmp(PATHS[i], "tank/", 5) || !strncmp(PATHS[i], "solarcharger/", 13)) continue;  // done above, per device
    String path = PATHS[i];
    path.replace("+", "0");
    victron_data_on_message(path.c_str(), nullptr, 0);
  }
}

// ---------- incoming ----------

static void onMessage(char* topicRaw, byte* payload, unsigned int len) {
  String topic(topicRaw);
  heardAt = millis();
  xSemaphoreTake(lock, portMAX_DELAY);
  status.messages++;
  xSemaphoreGive(lock);

  // Discovery (local only): N/<portalId>/system/0/Serial
  if (portalId.isEmpty()) {
    if (topic.startsWith("N/") && topic.endsWith("/system/0/Serial")) {
      discoveredId = topic.substring(2, topic.indexOf('/', 2));
    }
    return;
  }

  String base = "N/" + portalId + "/";
  if (!topic.startsWith(base)) return;
  String path = topic.substring(base.length());

  if (path == "full_publish_completed") {
    if (firstPublish) forgetMissing();
    firstPublish = false;
    noteLiveData();
    setState(LinkState::Live);
    Serial.println("MQTT: full publish completed");
    reportUnseen(true);
    return;
  }

  victron_data_on_message(path.c_str(), payload, len);
  if (!firstPublish) noteLiveData();

  for (int i = 0; i < PATH_COUNT; i++) {
    if (seen[i] || !matches(PATHS[i], path.c_str())) continue;
    seen[i] = true;
    xSemaphoreTake(lock, portMAX_DELAY);
    status.pathsSeen++;
    xSemaphoreGive(lock);
    // Values aren't secret; payload is {"value": ...}, or empty if the device went away
    String value = len ? String((const char*)payload, min(len, 64u)) : String("(empty: device gone)");
    Serial.printf("MQTT: seen %s = %s\n", path.c_str(), value.c_str());
  }
}

// ---------- connection steps ----------

static void wifiOff() {
  if (mdnsStarted) MDNS.end();  // it belongs to the interface that goes away with the WiFi
  mdnsStarted = false;
  WiFi.disconnect(true);
}

static bool waitForWifi(uint32_t timeout) {
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < timeout && !asleep) vTaskDelay(pdMS_TO_TICKS(50));
  return WiFi.status() == WL_CONNECTED;
}

// Straight to the access point used last time, without a scan: quicker after waking
static bool rejoin() {
  if (!lastChannel) return false;
  setState(LinkState::Joining);
  WiFi.begin(cfg.wifiSsid.c_str(), cfg.wifiPass.c_str(), lastChannel, lastBssid);
  if (waitForWifi(REJOIN_TIMEOUT_MS)) return true;
  if (!asleep) lastChannel = 0;  // it may have moved: look for it
  WiFi.disconnect();
  return false;
}

static bool scanAndJoin() {
  setState(LinkState::Scanning);
  int n = WiFi.scanNetworks();
  bool found = false;
  for (int i = 0; i < n && !found; i++) found = WiFi.SSID(i) == cfg.wifiSsid;
  WiFi.scanDelete();
  if (!found) {
    Serial.println("WiFi: saved network not in range");
    setState(LinkState::NetworkMissing);
    return false;
  }
  setState(LinkState::Joining);
  WiFi.begin(cfg.wifiSsid.c_str(), cfg.wifiPass.c_str());
  if (waitForWifi(JOIN_TIMEOUT_MS)) return true;
  Serial.println("WiFi: couldn't join");
  wifiOff();
  setState(LinkState::JoinFailed);
  return false;
}

// Join the saved WiFi, unless still joined from the last session (a switch
// from cloud to local keeps the WiFi up)
static bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  mode = LinkMode::None;
  WiFi.mode(WIFI_STA);
  if (!rejoin() && (asleep || !scanAndJoin())) return false;
  lastChannel = WiFi.channel();
  if (const uint8_t* b = WiFi.BSSID()) memcpy(lastBssid, b, sizeof(lastBssid));
  else lastChannel = 0;
  Serial.printf("WiFi: joined, IP %s\n", WiFi.localIP().toString().c_str());
  // Needed to look up venus.local; our own name tells displays apart on the network
  if (!mdnsStarted) mdnsStarted = MDNS.begin(device_hostname(cfg).c_str());
  return true;
}

// The Cerbo's address: an IP as typed, a .local name through mDNS, or plain DNS
static bool resolveCerbo(IPAddress& ip) {
  if (ip.fromString(cfg.mqttHost)) return true;
  String host = cfg.mqttHost;
  if (host.endsWith(".local")) {
    if (!mdnsStarted) return false;
    ip = MDNS.queryHost(host.substring(0, host.length() - 6), MDNS_TIMEOUT_MS);
    return ip != IPAddress((uint32_t)0);
  }
  return WiFi.hostByName(host.c_str(), ip) == 1;
}

// New at every start: VRM's broker can keep refusing one client ID after failed
// logins, even once the login is right (SPEC 5.2). First used with the WiFi on,
// so esp_random() is truly random. At most 23 characters, the MQTT 3.1.1 limit
// every broker must accept.
static const String& clientId() {
  static String id;
  if (id.isEmpty()) {
    char tail[5];
    snprintf(tail, sizeof(tail), "%04x", (unsigned)(esp_random() & 0xFFFF));
    id = "cyd-victron-" + device_id_suffix() + "-" + tail;
  }
  return id;
}

static void connectFailed(const char* label, bool tls) {
  int rc = mqtt.state();
  Serial.printf("%s: broker connect failed, state %d\n", label, rc);
  if (tls) {
    char err[100];
    if (tlsNet.lastError(err, sizeof(err))) Serial.printf("%s: TLS error: %s\n", label, err);
  }
  // 4 = bad username/password, 5 = not authorized
  setState(rc == 4 || rc == 5 ? LinkState::LoginRejected : LinkState::ConnectFailed, rc);
}

static bool connectLocal() {
  mode = LinkMode::Local;
  setState(LinkState::Connecting);
  IPAddress ip;
  if (!resolveCerbo(ip)) {
    Serial.printf("Local: Cerbo %s not found on this WiFi\n", cfg.mqttHost.c_str());
    setState(LinkState::CerboNotFound);
    return false;
  }
  cerboIp = ip;
  mqtt.setClient(plainNet);
  mqtt.setServer(cerboIp, cfg.mqttPort);
  bool ok = cfg.gxPass.isEmpty() ? mqtt.connect(clientId().c_str())
                                 : mqtt.connect(clientId().c_str(), cfg.mqttUser.c_str(), cfg.gxPass.c_str());
  if (!ok) {
    connectFailed("Local", false);
    return false;
  }
  Serial.printf("Local: broker %s (%s):%u connected\n", cfg.mqttHost.c_str(), cerboIp.toString().c_str(),
                cfg.mqttPort);
  return true;
}

// TLS verified against the Victron CA, always (SPEC 5.2, 7)
static bool connectCloud() {
  mode = LinkMode::Cloud;
  setState(LinkState::Connecting);
  cloudHost = brokerFor(cfg.portalId);
  mqtt.setClient(tlsNet);
  mqtt.setServer(cloudHost.c_str(), CLOUD_PORT);
  String password = "Token " + cfg.vrmToken;
  Serial.printf("Cloud: connecting to %s:%u as %s, Token %s\n", cloudHost.c_str(), CLOUD_PORT,
                mask_secret(cfg.vrmUser).c_str(), mask_secret(cfg.vrmToken).c_str());
  if (!mqtt.connect(clientId().c_str(), cfg.vrmUser.c_str(), password.c_str())) {
    connectFailed("Cloud", true);
    int rc = mqtt.state();
    cloudRejected = rc == 4 || rc == 5;
    cloudRejectedAt = millis();
    if (cloudRejected) Serial.printf("Cloud: login refused, next cloud try in %u min\n", (unsigned)(REJECTED_WAIT_MS / 60000));
    return false;
  }
  cloudRejected = false;
  Serial.println("Cloud: broker connected, certificate verified");
  return true;
}

// Prefer the ID the Cerbo announces; fall back to the one saved in setup
static bool findPortal() {
  setState(LinkState::FindingPortal);
  discoveredId = "";
  portalId = "";
  mqtt.subscribe("N/+/system/0/Serial");
  uint32_t start = millis();
  while (discoveredId.isEmpty() && millis() - start < DISCOVERY_MS && mqtt.connected() && !asleep) {
    mqtt.loop();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  mqtt.unsubscribe("N/+/system/0/Serial");

  if (!discoveredId.isEmpty()) {
    Serial.printf("Local: discovered portal ID %s\n", mask_secret(discoveredId).c_str());
    // Another trailer's Cerbo on the same WiFi (venus.local can find either):
    // refuse it rather than show someone else's system (SPEC 5.4)
    if (!cfg.portalId.isEmpty() && !cfg.portalId.equalsIgnoreCase(discoveredId)) {
      Serial.printf("Local: that's not our Cerbo (setup has %s); not using it. If two Cerbos share this WiFi, "
                    "put ours by IP address in setup instead of %s\n",
                    mask_secret(cfg.portalId).c_str(), cfg.mqttHost.c_str());
      setState(LinkState::WrongCerbo);
      return false;
    }
    portalId = discoveredId;
  } else if (!cfg.portalId.isEmpty()) {
    portalId = cfg.portalId;
    Serial.printf("Local: no portal ID announced, using the one from setup (%s)\n", mask_secret(portalId).c_str());
  } else {
    Serial.println("Local: portal ID not announced and none saved in setup");
    setState(LinkState::NoPortal);
    return false;
  }
  return true;
}

static bool tryLocal() {
  if (connectLocal() && findPortal()) {
    localFailStreak = 0;
    lastGood = LinkMode::Local;
    return true;
  }
  mqtt.disconnect();
  return false;
}

static bool tryCloud() {
  if (!cloudConfigured()) {
    Serial.println("Cloud: not set up (VRM portal ID, email or token missing), no fallback");
    return false;  // keeps the local failure as the status
  }
  if (cloudRejected && millis() - cloudRejectedAt < REJECTED_WAIT_MS) {
    mode = LinkMode::Cloud;
    setState(LinkState::LoginRejected);  // keep showing why; the Cerbo is still tried at the usual pace
    return false;
  }
  if (connectCloud()) {
    portalId = cfg.portalId;
    lastRescan = millis();
    lastGood = LinkMode::Cloud;
    return true;
  }
  mqtt.disconnect();
  return false;
}

// Shelly steps that are due, for up to this long (SPEC 5.9)
static void runShelly(uint32_t maxMs) {
  uint32_t start = millis();
  while (!asleep && WiFi.status() == WL_CONNECTED && shelly_due() && millis() - start < maxMs) shelly_run();
}

// Between attempts: ends early for sleep, waking, or a page that needs the connection now
static void waitToRetry(uint32_t ms, uint32_t wake) {
  uint32_t start = millis();
  while (!asleep && wake == wakes && millis() - start < ms) {
    runShelly(ms);
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(min(ms, (uint32_t)250))) && !shelly_due()) return;
  }
}

// One attempt (SPEC 5.3): join the WiFi, then the Cerbo directly and VRM over the same
// WiFi, starting with whichever worked last. Gives up between steps when the screen goes off.
static bool connectOnce() {
  if (!ensureWifi() || asleep) return false;
  runShelly(SHELLY_FIRST_MS);  // before the Cerbo and VRM, which can take a while when they don't answer
  if (lastGood != LinkMode::Cloud) return tryLocal() || (!asleep && tryCloud());
  if (tryCloud()) return true;
  LinkStatus why = mqtt_link_status();
  if (asleep) return false;
  if (tryLocal()) return true;
  mode = LinkMode::Cloud;  // both failed: show why VRM did, the one that normally works
  setState(why.state, why.mqttRc);
  return false;
}

static void subscribeAll() {
  heardAt = millis();
  setSilent(false);
  String base = "N/" + portalId + "/";
  for (int i = 0; i < PATH_COUNT; i++) mqtt.subscribe((base + PATHS[i]).c_str());
  mqtt.subscribe((base + "full_publish_completed").c_str());
  requestAll();
  Serial.printf("%s: subscribed to %d paths, keepalive sent\n", mode == LinkMode::Cloud ? "Cloud" : "Local",
                PATH_COUNT);
  // For bring-up: how close the net task came to its stack limit (TLS is the hungry part)
  Serial.printf("Net: task stack %u bytes spare\n", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
}

// While on cloud (SPEC 5.3 step 3): every 2 min, check whether the Cerbo's
// broker answers on the WiFi, without dropping the cloud connection. If it
// answers but local then fails, the wait doubles (up to 30 min), so a Cerbo
// that accepts connections but not our login doesn't keep knocking cloud offline.
static bool shouldSwitchToLocal() {
  if (mode != LinkMode::Cloud) return false;
  uint32_t wait = RESCAN_MS << min<uint8_t>(localFailStreak, 4);
  if (wait > RESCAN_MAX_MS) wait = RESCAN_MAX_MS;
  if (millis() - lastRescan < wait) return false;
  lastRescan = millis();
  IPAddress ip;
  if (!resolveCerbo(ip)) return false;
  WiFiClient probe;
  bool open = probe.connect(ip, cfg.mqttPort, PROBE_TIMEOUT_MS);
  probe.stop();
  if (open) {
    Serial.println("Cloud: Cerbo answers on this WiFi, switching to local");
    if (localFailStreak < 255) localFailStreak++;  // reset to 0 once local works
    lastGood = LinkMode::Local;                    // so the reconnect tries it first
  }
  return open;
}

// ---------- task ----------

// Screen off, MQTT closed: updates first, then WiFi off until the screen wakes (SPEC 6.10)
static void sleepUntilWoken() {
  if (WiFi.status() == WL_CONNECTED) ota_before_sleep(screenAwake);  // restarts the board after an install
  if (!asleep) return;
  wifiOff();
  mode = LinkMode::None;
  setState(LinkState::Off);
  // For bring-up: these must not shrink from one sleep to the next
  Serial.printf("Net: screen off, WiFi off (heap %u free, largest block %u)\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMaxAllocHeap());
  while (asleep) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  Serial.println("Net: screen on, connecting");
}

static void netTask(void*) {
  uint32_t retry = RETRY_MIN_MS;
  for (;;) {
    if (asleep) {
      sleepUntilWoken();
      retry = RETRY_MIN_MS;
      continue;
    }
    uint32_t wake = wakes;
    // The Temperatures page is open: SwitchBot first, while MQTT is closed (SPEC 5.8)
    if (switchbot_due()) {
      if (ensureWifi()) {
        setState(LinkState::Connecting);
        switchbot_run();
      } else if (!asleep) {
        switchbot_no_wifi();
      }
      if (asleep) continue;
    }
    if (!connectOnce()) {
      if (asleep || wake != wakes) continue;  // cut short by the screen going off
      waking = false;
      waitToRetry(retry, wake);
      retry = min(retry * 2, RETRY_MAX_MS);
      continue;
    }
    retry = RETRY_MIN_MS;
    subscribeAll();

    while (mqtt.connected() && WiFi.status() == WL_CONNECTED && !asleep) {
      mqtt.loop();
      if (waking && !firstPublish) {
        Serial.printf("Net: live data %u ms after waking\n", (unsigned)(millis() - wakeAt));
        waking = false;
      }
      keepAlive();
      if (millis() - lastUnseenReport > UNSEEN_REPORT_MS) reportUnseen(false);
      if (shouldSwitchToLocal()) break;
      if (ota_work_due()) break;  // update check or install: needs the memory MQTT's TLS uses
      if (switchbot_due()) break;  // the same
      if (shelly_due()) shelly_run();  // plain HTTP, so MQTT can stay open
      vTaskDelay(pdMS_TO_TICKS(2));
    }
    bool wifiUp = WiFi.status() == WL_CONNECTED;
    if (mqtt.connected() && wifiUp)
      Serial.printf("%s: closing the MQTT session\n", mode == LinkMode::Cloud ? "Cloud" : "Local");
    else Serial.printf("%s: connection lost%s\n", mode == LinkMode::Cloud ? "Cloud" : "Local",
                       wifiUp ? "" : " (WiFi dropped)");
    mqtt.disconnect();
    if (!wifiUp) wifiOff();
    // SPEC 5.7: with MQTT closed and the WiFi still up, a check or install asked for by a tap
    if (wifiUp && ota_work_due()) {
      setState(LinkState::Connecting);
      ota_run();  // restarts the board after a successful install
    }
  }
}

void mqtt_link_begin() {
  net_config_load(cfg);
  switchbot_begin(cfg.switchbotToken, cfg.switchbotKey);
  lock = xSemaphoreCreateMutex();
  if (!net_config_has_network(cfg)) {
    status.state = LinkState::NoNetwork;
    Serial.println("Link: no network saved, not starting");
    return;
  }
  tlsNet.setCACert(VENUS_CA);
  tlsNet.setHandshakeTimeout(TLS_HANDSHAKE_S);
  // PubSubClient's disconnect() uses its client without checking, so give it one
  // from the start: a failed Cerbo lookup disconnects before any connect set it
  mqtt.setClient(plainNet);
  mqtt.setBufferSize(1024);
  mqtt.setSocketTimeout(5);
  mqtt.setCallback(onMessage);
  WiFi.persistent(false);  // our own copy is in NVS; don't write flash on every wake
  wakeAt = millis();
  waking = true;
  // TLS needs more stack than plain MQTT
  if (xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 1, &task, 0) != pdPASS) waking = false;
}
