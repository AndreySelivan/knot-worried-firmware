#include "wifi_mgr.h"

#include <DNSServer.h>
#include <WiFi.h>
#include <esp_timer.h>
#include <freertos/semphr.h>

#include <atomic>

#include "../app_config.h"
#include "log_task.h"
#include "rtos.h"
#include "storage.h"
#include "time_svc.h"

using namespace ylog;
using namespace ywifi;
using ysettings::Key;

namespace wifi_mgr {
namespace {

constexpr size_t kMaxScan = 32;

DNSServer dns;
SemaphoreHandle_t mtx = nullptr;
State st = {};
char apSsid[24] = "YachtMonitor";

// Last scan result, shared with t_web and the supervisor under mtx.
ScanNet shared[kMaxScan];
size_t sharedCount = 0;
std::atomic<uint32_t> scanSeq{0};

// ---- t_net only ----
WifiStore* store = nullptr;
WifiFsm* fsm = nullptr;
ApPolicy policy;
ScanNet scanBuf[kMaxScan];
bool apOn = false;
bool apSecured = false;
uint8_t apIdx = 0;
uint64_t apRetryAtMs = 0;
int32_t lastOffReason = AP_OFF_USER;
bool radioScanning = false, scanForFsm = false, scanPrint = false, userScanWanted = false;
bool linkUp = false;
std::atomic<uint32_t> linkUpAtMs{0};  // millis() when the station connected; 0 = down (network update, D90)
uint8_t linkSlot = kNoSlot;
char pendingSsid[33] = {};
char pendingPass[65] = {};
bool pendingActive = false;
uint64_t attemptStartMs = 0;
bool failReported = false;

uint64_t nowMs() { return (uint64_t)(esp_timer_get_time() / 1000); }
void wipe(char* s, size_t n) { ycred::CredStore::wipe(s, n); }

uint32_t hostIp(const IPAddress& a) {
  return (uint32_t)a[0] << 24 | (uint32_t)a[1] << 16 | (uint32_t)a[2] << 8 | (uint32_t)a[3];
}
IPAddress toIp(uint32_t h) { return IPAddress((uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h); }

bool attempting() {
  NetState s = fsm->state();
  return s == NetState::BootLast || s == NetState::Trying || s == NetState::Retrying;
}

void logEvent(LogEventInput ev) { log_task::post(ev); }

void reloadSaved() {
  static SavedNet list[kSlots];
  size_t n = store->loadSaved(list, kSlots);
  fsm->setSaved(list, n, nowMs());
}

void endPending() {
  pendingActive = false;
  wipe(pendingPass, sizeof(pendingPass));
  pendingSsid[0] = 0;
}

// ---- radio actions requested by the state machine ----

class Driver : public WifiDriver {
 public:
  void startScan() override {
    scanForFsm = true;
    if (radioScanning) return;  // a user scan is running: share its result
    if (WiFi.scanNetworks(true, true) == WIFI_SCAN_FAILED) {
      Serial.println("[wifi] scan could not start");
      return;  // the state machine times out and waits
    }
    radioScanning = true;
  }

  void connect(const Candidate& c) override {
    char pass[65] = {};
    char ssid[33] = {};
    if (c.slot == kPendingSlot) {
      strlcpy(ssid, pendingSsid, sizeof(ssid));
      strlcpy(pass, pendingPass, sizeof(pass));
    } else {
      ysettings::WifiSlot w;
      if (!store->get(c.slot, w)) return;  // deleted meanwhile: the attempt times out
      strlcpy(ssid, w.ssid, sizeof(ssid));
      if (!store->password(c.slot, pass, sizeof(pass))) Serial.printf("[wifi] slot %u: password missing\n", c.slot);
    }
    bool anyBssid = true;
    for (int i = 0; i < 6; ++i) anyBssid &= c.bssid[i] == 0;
    WiFi.mode(apOn ? WIFI_AP_STA : WIFI_STA);
    WiFi.begin(ssid, pass[0] ? pass : nullptr, anyBssid ? 0 : c.channel, anyBssid ? nullptr : c.bssid, true);
    wipe(pass, sizeof(pass));
    attemptStartMs = nowMs();
    failReported = false;
    if (c.slot == kPendingSlot) Serial.printf("[wifi] trying \"%s\" (setup page)\n", ssid);
    else Serial.printf("[wifi] trying slot %u \"%s\"%s\n", c.slot, ssid,
                       fsm->state() == NetState::BootLast ? " (last good network)" : c.seen ? "" : " (not seen in scan)");
  }

  void disconnect() override { WiFi.disconnect(false, false); }
};

Driver driver;

// ---- access point ----

// Open by default; WPA2 when the user has set a password (DESIGN_NOTES.md spec section 5).
bool startAp(uint8_t idx) {
  const ApSubnet& sn = kApSubnets[idx];
  IPAddress ip = toIp(sn.ip);
  WiFi.mode(WIFI_AP_STA);
  char pass[65] = {};
  apSecured = storage::creds().get(ycred::CRED_AP_PASS, pass, sizeof(pass)) && pass[0];
  bool ok = WiFi.softAPConfig(ip, ip, toIp(sn.mask)) && WiFi.softAP(apSsid, apSecured ? pass : nullptr);
  wipe(pass, sizeof(pass));
  if (!ok) {
    logEvent(LogEventInput::make(EV_AP_OFF, SEV_WARN));
    apRetryAtMs = nowMs() + cfg::kApRetryMs;
    return false;
  }
  dns.start(53, "*", ip);
  apOn = true;
  apIdx = idx;
  LogEventInput ev = LogEventInput::make(EV_AP_ON).value(1);
  ev.data[4] = idx;
  ev.data[5] = apSecured ? 1 : 0;
  logEvent(ev);
  Serial.printf("Access point: %s (%s) | http://%s\n", apSsid, apSecured ? "WPA2" : "open", ip.toString().c_str());
  return true;
}

void stopAp(int32_t reason) {
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(true);  // modem sleep again (power, FIRMWARE_ARCHITECTURE.md section 10)
  apOn = false;
  logEvent(LogEventInput::make(EV_AP_OFF).value(reason));
}

uint8_t subnetForStation() {
  return chooseApSubnet(linkUp, linkUp ? hostIp(WiFi.localIP()) : 0, linkUp ? hostIp(WiFi.subnetMask()) : 0);
}

// The station joined a network that overlaps the AP subnet: move the AP.
void checkSubnet() {
  if (!apOn) return;
  uint8_t idx = subnetForStation();
  if (idx == apIdx) return;
  Serial.printf("[wifi] AP subnet overlaps the station network: moving AP to %s\n",
                toIp(kApSubnets[idx].ip).toString().c_str());
  dns.stop();
  WiFi.softAPdisconnect(false);
  apOn = false;
  startAp(idx);
}

void applyPolicy(uint64_t now) {
  uint16_t clients = apOn ? (uint16_t)WiFi.softAPgetStationNum() : 0;
  ApDecision d = policy.update(now, linkUp, clients, fsm->needSetup());
  if (d.change && !d.on) lastOffReason = d.offReason;
  if (policy.wantOn() && !apOn && (int64_t)(now - apRetryAtMs) >= 0) startAp(subnetForStation());
  else if (!policy.wantOn() && apOn) stopAp(lastOffReason);
}

void printRefusal(ApRefusal r) {
  if (r == ApRefusal::NoStation) Serial.println("[wifi] AP stays on: no router connection (no other way in)");
}

// The password changed: a running AP restarts so new clients see it.
void restartAp() {
  if (!apOn) return;
  dns.stop();
  WiFi.softAPdisconnect(false);
  apOn = false;
  startAp(subnetForStation());
}

// ---- scanning ----

bool fsmStable() {
  NetState s = fsm->state();
  return s == NetState::Connected || s == NetState::Waiting || s == NetState::Idle;
}

void startUserScan(bool print) {
  scanPrint |= print;
  if (radioScanning) return;
  if (!fsmStable()) {  // connecting: scan when the attempt is over
    userScanWanted = true;
    return;
  }
  userScanWanted = false;
  if (WiFi.scanNetworks(true, true) == WIFI_SCAN_FAILED) {
    Serial.println("[wifi] scan could not start");
    scanSeq++;  // wake waiting readers with an empty result
    return;
  }
  radioScanning = true;
}

void printScan(size_t n) {
  Serial.printf("[wifi] scan: %u network(s)\n", (unsigned)n);
  for (size_t i = 0; i < n; ++i) {
    uint8_t slot = scanBuf[i].ssid[0] ? store->findBySsid(scanBuf[i].ssid) : kNoSlot;
    Serial.printf("[wifi]   %4d dBm  ch %2u  %s%s\n", scanBuf[i].rssi, scanBuf[i].channel,
                  scanBuf[i].ssid[0] ? scanBuf[i].ssid : "(hidden)",
                  slot != kNoSlot ? (String("  <- saved, slot ") + slot).c_str() : "");
  }
}

void pollScan(uint64_t now) {
  if (!radioScanning) return;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  radioScanning = false;
  size_t cnt = 0;
  for (int i = 0; i < n && cnt < kMaxScan; ++i) {
    ScanNet& r = scanBuf[cnt++];
    memset(&r, 0, sizeof(r));
    strlcpy(r.ssid, WiFi.SSID(i).c_str(), sizeof(r.ssid));
    r.rssi = (int8_t)WiFi.RSSI(i);
    r.channel = (uint8_t)WiFi.channel(i);
    if (const uint8_t* b = WiFi.BSSID(i)) memcpy(r.bssid, b, 6);
  }
  WiFi.scanDelete();
  xSemaphoreTake(mtx, portMAX_DELAY);
  memcpy(shared, scanBuf, cnt * sizeof(ScanNet));
  sharedCount = cnt;
  xSemaphoreGive(mtx);
  scanSeq++;
  if (scanPrint) printScan(cnt);
  scanPrint = false;
  if (scanForFsm) {
    scanForFsm = false;
    fsm->onScanDone(scanBuf, cnt, now);
  }
}

// ---- station link ----

void pollLink(uint64_t now) {
  wl_status_t s = WiFi.status();
  bool up = s == WL_CONNECTED;
  if (up && !linkUp) {
    linkUp = true;
    linkUpAtMs = now ? now : 1;
    fsm->onConnected(now);
    uint8_t slot = fsm->current().slot;
    if (slot == kPendingSlot) {  // setup page network: save it now that it works
      uint8_t saved = kNoSlot;
      AddResult r = store->add(pendingSsid, pendingPass, kDefaultPriority, false, &saved);
      endPending();
      if (r == AddResult::Added || r == AddResult::Updated) {
        fsm->adoptSlot(saved);
        reloadSaved();
        logEvent(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_WIFI));
        slot = saved;
      } else {
        Serial.println("WARNING: connected, but the network could not be saved (20 slots full?)");
      }
    }
    linkSlot = slot;
    if (slot < kSlots) store->noteConnected(slot, (int8_t)WiFi.RSSI(), time_svc::nowUtc());
    logEvent(LogEventInput::make(EV_WIFI_CONNECTED).value(slot < kSlots ? slot : -1));
    Serial.printf("Wi-Fi connected: \"%s\" slot %d, %d dBm. Dashboard: http://%s\n", WiFi.SSID().c_str(),
                  slot < kSlots ? slot : -1, WiFi.RSSI(), WiFi.localIP().toString().c_str());
    checkSubnet();
  } else if (!up && linkUp) {
    linkUp = false;
    linkUpAtMs = 0;
    logEvent(LogEventInput::make(EV_WIFI_LOST, SEV_WARN).value(linkSlot < kSlots ? linkSlot : 0));
    Serial.println("[wifi] connection lost");
    linkSlot = kNoSlot;
    fsm->onLinkLost(now);
  } else if (!up && attempting() && !failReported && now - attemptStartMs >= cfg::kFailFastAfterMs &&
             (s == WL_CONNECT_FAILED || s == WL_NO_SSID_AVAIL)) {
    failReported = true;
    Serial.printf("[wifi] attempt failed (%s)\n", s == WL_NO_SSID_AVAIL ? "network not found" : "rejected");
    fsm->onAttemptFailed(now);
  }
}

// The setup page attempt ended without a connection.
void checkPending() {
  if (!pendingActive || linkUp) return;
  if (attempting() && fsm->current().slot == kPendingSlot) return;
  endPending();
  logEvent(LogEventInput::make(EV_WIFI_LOST, SEV_WARN).value(-1));
  Serial.println("[wifi] setup page network did not connect; it was not saved");
}

// ---- commands ----

void handle(NetCmd& c, uint64_t now) {
  switch (c.type) {
    case NetCmdType::Connect:
      if (pendingActive) break;
      strlcpy(pendingSsid, c.ssid, sizeof(pendingSsid));
      strlcpy(pendingPass, c.pass, sizeof(pendingPass));
      pendingActive = true;
      fsm->connectPending(now);
      break;
    case NetCmdType::ApStart:
      policy.request(ApRequest::On, linkUp, now);
      break;
    case NetCmdType::ApStop:
      printRefusal(policy.request(ApRequest::Off, linkUp, now));
      break;
    case NetCmdType::Add: {
      uint8_t slot = kNoSlot;
      AddResult r = store->add(c.ssid, c.pass, c.arg, false, &slot);
      static const char* const kText[] = {"added", "updated", "rejected: all 20 slots are used",
                                          "rejected: SSID 1-32 bytes, password empty or 8-63 characters",
                                          "storage error"};
      if (r == AddResult::Added || r == AddResult::Updated) {
        Serial.printf("[wifi] \"%s\" %s: slot %u, priority %u\n", c.ssid, kText[(int)r], slot, c.arg);
        logEvent(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_WIFI));
        reloadSaved();
      } else {
        Serial.printf("[wifi] \"%s\" %s\n", c.ssid, kText[(int)r]);
      }
      break;
    }
    case NetCmdType::Delete:
      if (store->remove(c.arg)) {
        Serial.printf("[wifi] slot %u deleted\n", c.arg);
        logEvent(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_WIFI));
        reloadSaved();
      } else {
        Serial.printf("[wifi] slot %u is empty\n", c.arg);
      }
      break;
    case NetCmdType::ConnectSlot:
      fsm->connectNow(c.arg == 255 ? kNoSlot : c.arg, now);
      break;
    case NetCmdType::Scan:
      startUserScan(c.arg == 1);
      break;
    case NetCmdType::Priority:
      if (store->setPriority(c.arg, c.arg2)) {
        Serial.printf("[wifi] slot %u priority %u\n", c.arg, c.arg2);
        logEvent(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_WIFI));
        reloadSaved();
      }
      break;
    case NetCmdType::ApPassword:
      if (!storage::creds().setApPassword(c.pass)) {
        Serial.println("[wifi] AP password rejected: 8-63 printable ASCII characters, or empty for an open network");
        break;
      }
      Serial.println(c.pass[0] ? "[wifi] AP password set (WPA2)" : "[wifi] AP is open (no password)");
      logEvent(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_AP));
      restartAp();
      break;
  }
  wipe(c.pass, sizeof(c.pass));
}

void publish(uint64_t now) {
  xSemaphoreTake(mtx, portMAX_DELAY);
  st.staConnected = linkUp;
  st.slot = linkUp ? linkSlot : kNoSlot;
  st.netState = (uint8_t)fsm->state();
  st.connectPending = pendingActive;
  st.apActive = apOn;
  st.apSecured = apOn ? apSecured : storage::creds().isSet(ycred::CRED_AP_PASS);
  st.apSubnet = apIdx;
  st.apClients = apOn ? (uint8_t)WiFi.softAPgetStationNum() : 0;
  st.apSecondsToOff = policy.secondsToOff(now, linkUp);
  st.apIp = apOn ? kApSubnets[apIdx].ip : 0;
  st.channel = (uint8_t)WiFi.channel();
  strlcpy(st.apSsid, apSsid, sizeof(st.apSsid));
  xSemaphoreGive(mtx);
}

#if YM_PROTOTYPE  // serial commands of prototype builds
// Splits a command line into words; "double quotes" keep spaces and allow an empty word.
size_t splitWords(const String& line, String* out, size_t cap) {
  size_t n = 0;
  size_t i = 0, len = line.length();
  while (i < len && n < cap) {
    while (i < len && line[i] == ' ') ++i;
    if (i >= len) break;
    String w;
    if (line[i] == '"') {
      ++i;
      while (i < len && line[i] != '"') w += line[i++];
      ++i;
    } else {
      while (i < len && line[i] != ' ') w += line[i++];
    }
    out[n++] = w;
  }
  return n;
}

bool parseNum(const String& s, long lo, long hi, long& v) {
  if (!s.length()) return false;
  char* end = nullptr;
  v = strtol(s.c_str(), &end, 10);
  return end && *end == 0 && v >= lo && v <= hi;
}

void printList(Print& out) {
  State s = state();
  out.printf("[wifi] state: %s | station %s", netStateName((NetState)s.netState),
             s.staConnected ? "connected" : "not connected");
  if (s.staConnected) out.printf(" (slot %u, %s)", s.slot, WiFi.localIP().toString().c_str());
  out.println();
  out.printf("[wifi] AP %s | %s | %s | clients %u", s.apActive ? "on" : "off", s.apSsid, s.apSecured ? "WPA2" : "open",
             s.apClients);
  if (s.apActive) out.printf(" | http://%s", ipString(s.apIp).c_str());
  if (s.apSecondsToOff >= 0) out.printf(" | off in %ld s if idle", (long)s.apSecondsToOff);
  out.println();
  ysettings::WifiSlot w;
  uint8_t last = store->last();
  int n = 0;
  for (uint8_t i = 0; i < kSlots; ++i) {
    if (!store->get(i, w)) continue;
    ++n;
    out.printf("[wifi]   slot %2u  prio %3u  %-32s  %s%s  last %d dBm%s%s\n", i, w.priority, w.ssid,
               (w.flags & ysettings::WifiSlot::kPasswordSet) ? "password set" : "open",
               (w.flags & ysettings::WifiSlot::kHidden) ? ", hidden" : "", w.lastRssi, i == last ? "  [last good]" : "",
               s.staConnected && i == s.slot ? "  [connected]" : "");
  }
  out.printf("[wifi] %d of %u slots used\n", n, kSlots);
}
#endif

}  // namespace

void beginEarly(const char* deviceId) {
  mtx = xSemaphoreCreateMutex();
  static WifiStore storeInstance(storage::settings(), storage::creds());
  static WifiFsm fsmInstance(driver);
  store = &storeInstance;
  fsm = &fsmInstance;
  size_t n = deviceId ? strlen(deviceId) : 0;
  snprintf(apSsid, sizeof(apSsid), "YachtMonitor-%s", n >= 4 ? deviceId + n - 4 : "0000");
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);  // the state machine decides when to reconnect
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(true);  // modem sleep while only the station runs
  policy.configure((uint32_t)storage::settings().getNum(Key::ApIdleMin));
  strlcpy(st.apSsid, apSsid, sizeof(st.apSsid));
  st.slot = kNoSlot;
}

void taskFn(void*) {
  rtos::watchdogSubscribe();
  static SavedNet list[kSlots];
  size_t n = store->loadSaved(list, kSlots);
  Serial.printf("[wifi] %u saved network(s), AP %s\n", (unsigned)n,
                storage::creds().isSet(ycred::CRED_AP_PASS) ? "password set (WPA2)" : "open");
  fsm->begin(list, n, store->last(), nowMs());
  NetCmd c;
  for (;;) {
    rtos::watchdogFeed();
    uint64_t now = nowMs();
    if (xQueueReceive(rtos::qNetCmd, &c, pdMS_TO_TICKS(10)) == pdTRUE) handle(c, now);
    now = nowMs();
    pollScan(now);
    pollLink(now);
    fsm->tick(now);
    checkPending();
    if (userScanWanted && !radioScanning && fsmStable()) startUserScan(false);
    applyPolicy(now);
    if (apOn) dns.processNextRequest();
    publish(now);
  }
}

bool post(const NetCmd& cmd) { return xQueueSend(rtos::qNetCmd, &cmd, pdMS_TO_TICKS(100)) == pdTRUE; }

State state() {
  xSemaphoreTake(mtx, portMAX_DELAY);
  State s = st;
  xSemaphoreGive(mtx);
  return s;
}

size_t scan(ScanNet* out, size_t cap, uint32_t timeoutMs) {
  uint32_t seq = scanSeq.load();
  NetCmd c = {};
  c.type = NetCmdType::Scan;
  if (!post(c)) return 0;
  uint32_t start = millis();
  while (scanSeq.load() == seq) {
    if (millis() - start >= timeoutMs) return 0;
    rtos::watchdogFeed();
    delay(50);
  }
  xSemaphoreTake(mtx, portMAX_DELAY);
  size_t n = sharedCount < cap ? sharedCount : cap;
  memcpy(out, shared, n * sizeof(ScanNet));
  xSemaphoreGive(mtx);
  return n;
}

String ipString(uint32_t h) { return toIp(h).toString(); }

size_t savedList(SavedView* out, size_t cap) {
  if (!store) return 0;
  size_t n = 0;
  ysettings::WifiSlot w;
  uint8_t last = store->last();
  for (uint8_t i = 0; i < kSlots && n < cap; ++i) {
    if (!store->get(i, w)) continue;
    SavedView& v = out[n++];
    v.slot = i;
    v.priority = w.priority;
    v.lastRssi = w.lastRssi;
    v.lastOkUtc = w.lastOkUtc;
    v.hasPassword = w.flags & ysettings::WifiSlot::kPasswordSet;
    v.hidden = w.flags & ysettings::WifiSlot::kHidden;
    v.lastGood = i == last;
    strlcpy(v.ssid, w.ssid, sizeof(v.ssid));
  }
  return n;
}

int8_t rssi() { return WiFi.status() == WL_CONNECTED ? (int8_t)WiFi.RSSI() : 0; }
uint32_t stationUpMs() {
  uint32_t at = linkUpAtMs.load();
  return at && WiFi.status() == WL_CONNECTED ? millis() - at : 0;
}
String stationIp() { return WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : String(""); }
String stationSsid() { return WiFi.status() == WL_CONNECTED ? WiFi.SSID() : String(""); }

bool handleCommand(const String& line, Print& out) {
#if YM_PROTOTYPE
  if (!store) return false;
  String w[5];
  size_t n = splitWords(line, w, 5);
  if (!n) return false;
  NetCmd c = {};
  long v = 0;
  const String& cmd = w[0];
  if (cmd == "wifiadd") {
    long prio = kDefaultPriority;
    if (n < 3 || (n >= 4 && !parseNum(w[3], 0, 255, prio))) {
      out.println("usage: wifiadd <ssid> <password> [priority 0-255]   (quotes for spaces, \"\" for open)");
      return true;
    }
    c.type = NetCmdType::Add;
    c.arg = (uint8_t)prio;
    strlcpy(c.ssid, w[1].c_str(), sizeof(c.ssid));
    strlcpy(c.pass, w[2].c_str(), sizeof(c.pass));
    if (w[1].length() > 32) {
      out.println("[wifi] rejected: SSID longer than 32 bytes");
    } else if (!post(c)) {
      out.println("[wifi] busy, try again");
    }
    wipe(c.pass, sizeof(c.pass));
    for (size_t i = 0; i < n; ++i) w[i] = "";
  } else if (cmd == "wifidel") {
    if (n != 2 || !parseNum(w[1], 0, kSlots - 1, v)) {
      out.println("usage: wifidel <slot 0-19>");
      return true;
    }
    c.type = NetCmdType::Delete;
    c.arg = (uint8_t)v;
    post(c);
  } else if (cmd == "wifilist") {
    printList(out);
  } else if (cmd == "wifiscan") {
    c.type = NetCmdType::Scan;
    c.arg = 1;
    out.println(post(c) ? "[wifi] scanning..." : "[wifi] busy, try again");
  } else if (cmd == "wificonnect") {
    c.type = NetCmdType::ConnectSlot;
    c.arg = 255;
    if (n >= 2) {
      if (!parseNum(w[1], 0, kSlots - 1, v)) {
        out.println("usage: wificonnect [slot 0-19]");
        return true;
      }
      c.arg = (uint8_t)v;
    }
    post(c);
  } else if (cmd == "apon" || cmd == "apoff") {
    c.type = cmd == "apon" ? NetCmdType::ApStart : NetCmdType::ApStop;
    post(c);
  } else if (cmd == "wifisleep") {  // modem sleep on/off until restart (radio diagnosis)
    bool on = w[1] != "off";
    WiFi.setSleep(on);
    out.printf("[wifi] modem sleep %s, RSSI %d dBm\n", on ? "on" : "off", WiFi.RSSI());
  } else if (cmd == "appass") {
    if (n != 2) {
      out.println("usage: appass <password 8-63>   or   appass \"\"  (open network)");
      return true;
    }
    c.type = NetCmdType::ApPassword;
    strlcpy(c.pass, w[1].c_str(), sizeof(c.pass));
    if (!post(c)) out.println("[wifi] busy, try again");
    wipe(c.pass, sizeof(c.pass));
    w[1] = "";
  } else {
    return false;
  }
  return true;
#else
  (void)line;
  (void)out;
  return false;
#endif
}

}  // namespace wifi_mgr
