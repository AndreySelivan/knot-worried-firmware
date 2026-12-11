#include "cloud.h"

#include <WiFi.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/semphr.h>

#include <atomic>

#include "../app_config.h"
#include "../core/channel_snapshot.h"
#include "../core/log_types.h"
#include "../core/settings.h"
#include "../platform/https_transport.h"
#include "log_task.h"
#include "ota.h"
#include "sensors.h"
#include "storage.h"
#include "time_svc.h"
#include "wifi_mgr.h"

using ysync::ClaimResult;
using ysync::Op;

namespace cloud {
namespace {

struct LogAdapter : ysync::LogSource {
  uint32_t epoch() override { return log_task::syncInfo().epoch; }
  uint32_t sentSeq() override { return log_task::syncInfo().sentSeq; }
  uint32_t unsent() override { return log_task::syncInfo().unsent; }
  uint8_t usedPct() override { return log_task::syncInfo().usedPct; }
  size_t read(uint32_t after, size_t max, uint8_t* out, uint32_t& first, uint32_t& last) override {
    return log_task::readPacked(after, max, out, first, last);
  }
  bool markSent(uint32_t seq) override { return log_task::markSent(seq); }
};

HttpsTransport http;
LogAdapter logSrc;
ysync::SyncClient client;
bool ready = false;
std::atomic<bool> syncOn{false};  // ym-net/sync_on: no requests to the server while off
SemaphoreHandle_t mtx;
ysync::Status snap;
char queuedEmail[96];
bool queuedUnlink = false;
String hostName;
std::atomic<bool> hbAsked{false};      // "Check now" on the Update screen
std::atomic<bool> limitsAsked{false};  // Sensors page saved (D105)
std::atomic<uint32_t> hbOk{0};         // accepted heartbeats in this run (confirmation of a server update)
std::atomic<uint64_t> aliveMs{0};      // t_sync life mark (D114)
#if YM_PROTOTYPE
std::atomic<bool> stallTest{false};    // prototype "syncstall": t_sync stops marking (supervisor check)
#endif

struct Lock {
  Lock() { xSemaphoreTake(mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(mtx); }
};

void rnd(uint8_t* b, size_t n) { esp_fill_random(b, n); }

void onEvent(uint8_t type, int32_t value) {
  log_task::post(ylog::LogEventInput::make(type, type == ylog::EV_SERVER_BLOCKED ? ylog::SEV_WARN : ylog::SEV_INFO)
                     .value(value));
  const char* what = type == ylog::EV_SERVER_CONNECTED ? "server connected"
                     : type == ylog::EV_SERVER_LOST    ? "server lost"
                     : type == ylog::EV_SERVER_BLOCKED ? "blocked by the server (403 Not available), next try in 6 h"
                                                       : "no longer blocked by the server";
  Serial.printf("[cloud] %s (%ld)\n", what, (long)value);
}

const char* opName(Op op) {
  switch (op) {
    case Op::Register: return "register";
    case Op::Claim: return "claim";
    case Op::Batch: return "events";
    case Op::Heartbeat: return "heartbeat";
    default: return "-";
  }
}

// Link state as on the Cloud screen.
String claimText(const ysync::Status& s) {
  if (s.claim == ysync::Claim::Linked) return String("linked to ") + s.email;
  if (s.claim == ysync::Claim::Pending) return String("link sent to ") + (s.sentTo[0] ? s.sentTo : s.email) + ", waiting for confirmation";
  return "not linked";
}

}  // namespace

// Heartbeat "sensors": channel 1 of current / voltage, T1 (or the SHT enclosure temperature without DS18B20, D107),
// humidity, bilge water (D80). Read at send time only.
void sensorSnapshot(ysync::SensorSnapshot& o) {
  sensors::Snapshot s = sensors::snapshot();
  const ysens::WaterView& w = s.water;
  o.hasWater = s.waterFitted && s.cfg.waterOn && w.measured && !w.fault && w.state != ysens::WaterState::Unknown;
  o.wet = w.state == ysens::WaterState::Wet;
  o.hasCurrent = s.amps[0].valid;
  o.currentMa = s.amps[0].value;
  // Saturated sensor: no value, but the pump runs. Pump 1 not marked as a pump (D108): null.
  o.hasPump = (s.amps[0].valid || s.pumpRunning[0]) && s.cc.prioOn(ysens::chanOfCur(s.cc.pump1(s.cfg)));
  o.pumpOn = s.pumpRunning[0];
  o.hasVoltage = s.volt[0].valid;
  o.voltageMv = s.volt[0].value;
  ysync::pickTemp(s.temps, s.temp[0].valid, s.temp[0].value, s.enclosure.valid, s.enclosure.value, o);
  o.hasHumidity = s.rh.valid;
  o.humidityMilli = s.rh.value;
}

// Heartbeat "limits" (D105): V1 thresholds and the shared temperature pair for each connected sensor, named T1..T8.
void limitsSnapshot(ysync::LimitsSnapshot& o) {
  sensors::Snapshot s = sensors::snapshot();
  ysens::VoltSource v1 = s.voltSource[0];
  o.hasVolt = (v1 == ysens::VoltSource::Ina226 && s.ina == ysens::Presence::Present) ||
              (v1 == ysens::VoltSource::AdsDivider && s.adsVolt == ysens::Presence::Present);
  o.vLowMv = s.cfg.volt[0].lowMv;
  o.vHighMv = s.cfg.volt[0].highMv;
  for (uint8_t i = 0; i < ysens::kMaxTemps && o.temps < ysync::kLimitsMaxTemps; ++i)
    if (s.tempPresence[i] == ysens::Presence::Present) o.tempCh[o.temps++] = (uint8_t)(i + 1);
  o.tLowC10 = s.cfg.tempLowC10;
  o.tHighC10 = s.cfg.tempHighC10;
}

// Heartbeat "chd" / "chv" (D108, D111): every listed channel in description order with its journal source,
// Priority, norm, shunt, pump thresholds, name, show, words and value; "chv.o" and "lh" from the log in one moment.
void channelsSnapshot(ysync::ChannelsSnapshot& o) {
  using namespace ysens;
  sensors::Snapshot s = sensors::snapshot();
  static ChannelLabels labels;  // t_sync only; ~3.7 KB off its stack
  sensors::channelLabels(labels);
  EdgeSet edges;
  log_task::edgeState(edges, o.lh);
  o.n = 0;
  for (uint8_t i = 0; i < kChanCount && o.n < ysync::kChannelsMax; ++i) {
    if (!s.listed[i]) continue;
    ChanId id = (ChanId)i;
    ysync::ChannelEntry& e = o.e[o.n++];
    bool internal = chanType(id) == 'i' &&
                    s.currentSource[chanSlot(id, s.cfg, s.v1Ina)] == CurrentSource::InternalAdc;  // D66
    describeChannel(id, s.cfg, s.cc, &labels, s.v1Ina, internal, e);
    Reading r = sensors::channelValue(s, id);
    e.valid = r.valid;
    e.value = r.value;
    e.out = edges.out(e.src);
  }
}

String serverUrl() { return String(http.base()); }

bool begin(const char* deviceId) {
  mtx = xSemaphoreCreateMutex();
  if (!mtx) return false;
  char url[128] = {};
  storage::settings().getStr(ysettings::Key::ServerUrl, url, sizeof(url));
  if (!url[0] || !http.setBase(url)) {
    if (url[0]) Serial.printf("[cloud] srv_url '%s' is not https://, using the default\n", url);
    http.setBase(ysync::kDefaultUrl);
  }
  hostName = http.host().c_str();
  ysync::Deps d;
  d.kv = &storage::mainKv();
  d.creds = &storage::creds();
  d.http = &http;
  d.log = &logSrc;
  d.random = rnd;
  d.event = onEvent;
  d.deviceId = deviceId;
  d.fw = YM_FW_VERSION;
  d.sensors = sensorSnapshot;
  d.limits = limitsSnapshot;
  d.channels = channelsSnapshot;
  d.otaJson = ota::heartbeatOta;
  d.onHeartbeat = ota::onHeartbeat;
  ota::attachServer(http.base());
  ready = client.begin(d);
  using KS = ysync::SyncClient::KeyState;
  KS ks = client.keyState();
  if (ks == KS::Unreadable || ks == KS::Malformed || ks == KS::NotSaved)
    Serial.printf("ERROR: device key %s: server sync off in this run; the key is not replaced (D114)\n",
                  ks == KS::Unreadable ? "cannot be read (nvs_sec)" : ks == KS::Malformed ? "is damaged" : "could not be saved");
  syncOn = storage::settings().getNum(ysettings::Key::SyncOn) != 0;
  snap = client.status(0);
  Serial.printf("[cloud] server %s, device %s, sync %s\n", http.base(), snap.deviceId, syncOn ? "on" : "off");
  return ready;
}

void taskFn(void*) {
  // Not on the task watchdog: one HTTPS request may take up to ~20 s (TLS, weak radio).
  uint32_t dnsAtMs = 0;
  bool internet = false, wasConnected = false;
  for (;;) {
    markAlive();
    vTaskDelay(pdMS_TO_TICKS(1000));
#if YM_PROTOTYPE
    while (stallTest.load()) vTaskDelay(pdMS_TO_TICKS(1000));  // no marks: the supervisor must restart the central
#endif
    if (!ready) continue;
    char email[96] = {};
    bool unlink = false;
    {
      Lock l;
      memcpy(email, queuedEmail, sizeof(email));
      ycred::CredStore::wipe(queuedEmail, sizeof(queuedEmail));
      unlink = queuedUnlink;
      queuedUnlink = false;
    }
    if (unlink) {
      bool ok = client.unlink();
      log_task::post(ylog::LogEventInput::make(ylog::EV_SETTINGS_CHANGED).value(ylog::SG_SERVER));
      Serial.printf("[cloud] local link state erased%s (the key stays; remove the yacht on the website)\n",
                    ok ? "" : " (INCOMPLETE)");
    }
    if (email[0]) client.requestClaim(email);
    ycred::CredStore::wipe(email, sizeof(email));
    if (!syncOn) {  // no requests to the server; the page still shows the state
      Lock l;
      snap = client.status((uint64_t)esp_timer_get_time() / 1000);
      continue;
    }

    wifi_mgr::State ws = wifi_mgr::state();
    uint32_t nowMs = millis();
    if (!ws.staConnected) {
      internet = false;
    } else if (!wasConnected || nowMs - dnsAtMs >= 60000) {
      IPAddress ip;
      internet = WiFi.hostByName(hostName.c_str(), ip) == 1;
      dnsAtMs = millis();
    }
    wasConnected = ws.staConnected;
    ylog::Stamp t = time_svc::stamp();
    ysync::LinkInput in;
    in.staConnected = ws.staConnected;
    in.rssi = wifi_mgr::rssi();
    in.internet = internet;
    in.timeTrust = t.trust;
    in.utc = t.utc;
    in.uptimeS = t.uptimeS;
    uint64_t now64 = (uint64_t)esp_timer_get_time() / 1000;
    if (hbAsked.exchange(false)) client.requestHeartbeat();
    if (limitsAsked.exchange(false)) client.limitsChanged();
    Op op = client.tick(now64, in);
    hbOk = client.heartbeatsOk();
    if (op == Op::None) ota::netTick();  // update from the server: one step, may download (blocks this task)
    ysync::Status s = client.status(now64);
    // Release builds print only failed requests; prototype builds print every request (D86).
    if (op != Op::None && (YM_PROTOTYPE || s.lastStatus < 200 || s.lastStatus >= 300)) {
      Serial.printf("[cloud] %s -> %d, unsent %lu%s\n", opName(op), s.lastStatus, (unsigned long)s.unsent,
                    s.retryInS ? (", retry in " + String(s.retryInS) + " s").c_str() : "");
#if YM_PROTOTYPE
      if (op == Op::Heartbeat) Serial.printf("[cloud] heartbeat body: %s\n", client.lastHeartbeatBody().c_str());
#endif
      if (!s.connected && s.lastStatus < 0) internet = false;  // check the name again next time
    }
    Lock l;
    snap = s;
    if (queuedEmail[0]) snap.claimResult = ClaimResult::Queued;
  }
}

ysync::Status status() {
  Lock l;
  return snap;
}

uint64_t lastAliveMs() { return aliveMs.load(); }
void markAlive() { aliveMs = (uint64_t)esp_timer_get_time() / 1000; }

ClaimResult requestClaim(const char* email) {
  if (!ysync::validEmail(email)) return ClaimResult::Invalid;
  Lock l;
  snprintf(queuedEmail, sizeof(queuedEmail), "%s", email);
  snap.claimResult = ClaimResult::Queued;
  return ClaimResult::Queued;
}

bool syncEnabled() { return syncOn; }

void requestHeartbeat() { hbAsked = true; }
void limitsChanged() { limitsAsked = true; }
uint32_t heartbeatsOk() { return hbOk; }
ysync::FetchResult fetchFirmware(const char* path, uint32_t from, ysync::ChunkSink sink, void* ctx) {
  return client.fetch(path, from, sink, ctx);
}

bool setSync(bool on) {
  if (!storage::settings().setNum(ysettings::Key::SyncOn, on ? 1 : 0)) return false;
  syncOn = on;
  log_task::post(ylog::LogEventInput::make(ylog::EV_SETTINGS_CHANGED).value(ylog::SG_SERVER));
  return true;
}

void requestUnlink() {
  Lock l;
  queuedUnlink = true;
  ycred::CredStore::wipe(queuedEmail, sizeof(queuedEmail));
}

bool eraseBinding() { return ysync::SyncClient::eraseBinding(storage::mainKv()); }

bool handleCommand(const String& line, Print& out) {
#if YM_PROTOTYPE
  if (line.startsWith("cloudclaim ")) {
    String e = line.substring(11);
    e.trim();
    out.println(requestClaim(e.c_str()) == ClaimResult::Queued ? "[cloud] claim queued" : "[cloud] invalid e-mail");
    return true;
  }
  if (line == "cloud on" || line == "cloud off") {
    setSync(line == "cloud on");
    out.printf("[cloud] sync %s\n", syncOn ? "on" : "off");
    return true;
  }
  if (line == "cloudunlink") {
    requestUnlink();
    out.println("[cloud] unlink queued");
    return true;
  }
  if (line == "syncstall") {  // D114 check: t_sync stops marking; the supervisor restarts after cfg::kSyncStallMs
    stallTest = true;
    out.printf("[cloud] t_sync stalled on purpose; restart expected in %lu s\n", (unsigned long)(cfg::kSyncStallMs / 1000));
    return true;
  }
#endif
  if (line != "cloud") return false;
  ysync::Status s = status();
  out.printf("[cloud] server %s, device %s\n", http.base(), s.deviceId);
  out.printf("[cloud] sync %s, %s%s, %s, %s, good signal %s, heartbeat every %lu s\n", syncOn ? "on" : "off",
             s.registered ? "registered" : "not registered",
             s.conflict ? " (409: linked to another account)" : s.blocked ? " (403: blocked by the server)" : "",
             claimText(s).c_str(), s.connected ? "connected" : "not connected", s.goodLink ? "yes" : "no",
             (unsigned long)s.heartbeatEveryS);
  out.printf("[cloud] channels (%s): %s\n", s.channelsV == 2 ? "v2, D111" : "D108", !s.channels ? "server does not ask for them (heartbeat as 3.5.11)"
                                                 : s.channelsSent ? (String("description stored, rev ") + s.channelsRev).c_str()
                                                                  : "server knows channels, description not stored yet");
  out.printf("[cloud] unsent %lu, last send %s, last status %d, retry in %lu s\n", (unsigned long)s.unsent,
             s.lastSendUtc ? time_svc::iso(s.lastSendUtc).c_str() : "never", s.lastStatus,
             (unsigned long)s.retryInS);
  return true;
}

}  // namespace cloud
