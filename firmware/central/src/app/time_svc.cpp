#include "time_svc.h"

#include <WiFi.h>
#include <esp_sntp.h>
#include <esp_timer.h>
#include <freertos/semphr.h>
#include <sys/time.h>

#include "../app_config.h"
#include "../board_pins.h"
#include "../platform/wire_rtc_bus.h"
#include "log_task.h"
#include "storage.h"

using namespace ylog;
using namespace ytime;

namespace time_svc {
namespace {

WireRtcBus bus(pins::kI2cSda, pins::kI2cScl, cfg::kI2cHz, kDs3231Addr);
Ds3231 rtc(bus);
TimeService* svc = nullptr;  // created in begin(): needs settings

// Snapshot for stamp(): readers never wait for I2C.
portMUX_TYPE snapMux = portMUX_INITIALIZER_UNLOCKED;
bool snapKnown = false;
uint64_t snapUtcMs = 0, snapMonoMs = 0;
uint8_t snapTrust = 0;
uint32_t appliedVersion = 0;

// SNTP result, handed from the lwIP task to loopTask.
portMUX_TYPE ntpMux = portMUX_INITIALIZER_UNLOCKED;
bool ntpPending = false;
uint64_t ntpUtcMs = 0, ntpAtMs = 0;
bool sntpStarted = false;
bool ntpDisabled = false;  // prototype `ntpoff`, until `ntpon` or restart
char ntpServer[64];  // SNTP keeps the pointer

uint64_t monoMs() { return (uint64_t)(esp_timer_get_time() / 1000); }

// Page requests, handed to loopTask.
portMUX_TYPE reqMux = portMUX_INITIALIZER_UNLOCKED;
SemaphoreHandle_t reqLock = nullptr;  // one requester at a time
struct Request {
  uint32_t id;
  uint8_t kind;  // 1 set time, 2 NTP
  uint32_t utc;
  bool on;
  char server[64];
};
Request req = {};
uint32_t doneId = 0;
SetResult doneResult = SetResult::Ok;
PageStatus page = {};
uint64_t pageAtMs = 0;

void sink(void*, const LogEventInput& ev, const Stamp& when) { log_task::postAt(ev, when); }

// After every service call: refresh the snapshot and, if the base moved, the system clock.
void publish() {
  uint64_t m = monoMs();
  bool known = svc->known();
  uint64_t u = svc->nowUtcMs(m);
  portENTER_CRITICAL(&snapMux);
  snapKnown = known;
  snapUtcMs = u;
  snapMonoMs = m;
  snapTrust = svc->trust();
  portEXIT_CRITICAL(&snapMux);
  if (known && svc->baseVersion() != appliedVersion) {
    appliedVersion = svc->baseVersion();
    timeval tv = {(time_t)(u / 1000), (suseconds_t)((u % 1000) * 1000)};
    settimeofday(&tv, nullptr);
  }
}

void onSntp(timeval* tv) {
  uint64_t at = monoMs();
  portENTER_CRITICAL(&ntpMux);
  ntpUtcMs = (uint64_t)tv->tv_sec * 1000 + (uint64_t)(tv->tv_usec / 1000);
  ntpAtMs = at;
  ntpPending = true;
  portEXIT_CRITICAL(&ntpMux);
}

// (Re)starts SNTP; a restart sends a request right away.
void startSntp() {
  storage::settings().getStr(ysettings::Key::NtpServer, ntpServer, sizeof(ntpServer));
  if (!ntpServer[0]) strlcpy(ntpServer, "pool.ntp.org", sizeof(ntpServer));
  sntp_set_time_sync_notification_cb(onSntp);
  sntp_set_sync_interval(cfg::kNtpSyncEveryMs);
  configTime(0, 0, ntpServer);
  sntpStarted = true;
}

// esp_sntp_stop() queues the stop to the lwIP thread (tcpip_callback): safe from any task.
void stopSntp() {
  esp_sntp_stop();
  sntpStarted = false;
}

#if YM_PROTOTYPE  // serial status for the prototype commands
const char* trustName(uint8_t t) { return t == TRUST_NTP ? "NTP" : t == TRUST_MANUAL ? "manual" : "unconfirmed"; }
const char* srcName(uint8_t s) { return s == 2 ? "NTP" : s == 1 ? "manual" : "never set by us"; }

void printStatus(Print& out) {
  TimeStatus s = svc->status(monoMs());
  out.printf("[time] now %s | trust %u (%s) | anchor %s | NTP this boot %s\n", iso(s.utc).c_str(), s.trust,
             trustName(s.trust), s.anchored ? "written" : "none", s.ntpThisBoot ? "yes" : "no");
  if (!s.rtcPresent) {
    out.printf("[time] RTC: not present | probe every %lu s\n", (unsigned long)s.probeIntervalS);
  } else if (!s.rtcReadOk) {
    out.println("[time] RTC: present, read failed");
  } else {
    out.printf("[time] RTC: %s | OSF %u | last set by %s\n", s.rtcTimeValid ? iso(s.rtcUtc).c_str() : "invalid registers",
               s.rtcOsf ? 1 : 0, srcName(s.src));
  }
  out.printf("[time] SNTP %s (%s) | last NTP %s | last correction %ld s | RTC errors %lu\n",
             ntpDisabled ? "OFF (ntpoff)" : sntpStarted ? "started" : "not started", ntpServer[0] ? ntpServer : "-", iso(s.lastNtpUtc).c_str(),
             (long)s.lastCorrectionS, (unsigned long)s.rtcErrors);
  out.printf("[time] accepted from %s (firmware build %s %s minus 1 day)\n", iso(svc->minValidUtc()).c_str(), __DATE__, __TIME__);
}
#endif

}  // namespace

String iso(uint32_t utc) {
  if (!utc) return "unknown";
  int y, mo, d, h, mi, s;
  unixToCivil(utc, y, mo, d, h, mi, s);
  char b[24];
  snprintf(b, sizeof(b), "%04d-%02d-%02dT%02d:%02d:%02dZ", y, mo, d, h, mi, s);
  return String(b);
}

namespace {

void applyNtp(bool on, const char* server) {
  if (server && server[0]) storage::settings().setStr(ysettings::Key::NtpServer, server);
  storage::settings().setNum(ysettings::Key::NtpOn, on ? 1 : 0);
  ntpDisabled = !on;
  svc->setNtpEnabled(on);
  if (!on || (server && server[0])) stopSntp();  // a new server takes effect on the next start
}

void refreshPage() {
  PageStatus p = {};
  p.st = svc->status(monoMs());
  p.minValidUtc = svc->minValidUtc();
  p.ntpOn = !ntpDisabled;
  p.sntpStarted = sntpStarted;
  storage::settings().getStr(ysettings::Key::NtpServer, p.server, sizeof(p.server));
  portENTER_CRITICAL(&reqMux);
  page = p;
  portEXIT_CRITICAL(&reqMux);
  pageAtMs = monoMs();
}

void serveRequest() {
  Request r;
  portENTER_CRITICAL(&reqMux);
  r = req;
  bool pending = req.id != doneId;
  portEXIT_CRITICAL(&reqMux);
  if (!pending) return;
  SetResult res = SetResult::Ok;
  if (r.kind == 1) res = setByUser(r.utc);
  else if (r.kind == 2) applyNtp(r.on, r.server);
  refreshPage();
  portENTER_CRITICAL(&reqMux);
  doneResult = res;
  doneId = r.id;
  portEXIT_CRITICAL(&reqMux);
}

bool sendRequest(const Request& r, SetResult* result, uint32_t timeoutMs) {
  if (!reqLock) return false;
  xSemaphoreTake(reqLock, portMAX_DELAY);
  static uint32_t nextId = 1;
  Request q = r;
  q.id = nextId++;
  portENTER_CRITICAL(&reqMux);
  req = q;
  portEXIT_CRITICAL(&reqMux);
  uint32_t start = millis();
  bool ok = false;
  for (;;) {
    portENTER_CRITICAL(&reqMux);
    ok = doneId == q.id;
    if (ok && result) *result = doneResult;
    portEXIT_CRITICAL(&reqMux);
    if (ok || millis() - start >= timeoutMs) break;
    delay(20);
  }
  xSemaphoreGive(reqLock);
  return ok;
}

}  // namespace

PageStatus pageStatus() {
  portENTER_CRITICAL(&reqMux);
  PageStatus p = page;
  portEXIT_CRITICAL(&reqMux);
  return p;
}

bool requestSet(uint32_t utc, SetResult& result, uint32_t timeoutMs) {
  Request r = {};
  r.kind = 1;
  r.utc = utc;
  return sendRequest(r, &result, timeoutMs);
}

bool requestNtp(bool on, const char* server, uint32_t timeoutMs) {
  Request r = {};
  r.kind = 2;
  r.on = on;
  strlcpy(r.server, server ? server : "", sizeof(r.server));
  return sendRequest(r, nullptr, timeoutMs);
}

void begin() {
  reqLock = xSemaphoreCreateMutex();
  static TimeService instance(rtc, storage::settings(), minValidFromBuild(__DATE__, __TIME__), sink, nullptr);
  svc = &instance;
  if (!bus.begin()) Serial.println("WARNING: I2C init failed; RTC unavailable");
  svc->setProbeIntervalS((uint32_t)storage::settings().getNum(ysettings::Key::RtcProbeS));
  ntpDisabled = storage::settings().getNum(ysettings::Key::NtpOn) == 0;
  svc->setNtpEnabled(!ntpDisabled);
  svc->begin(monoMs());
  publish();
  refreshPage();
  Serial.printf("Time: %s (trust %u), RTC %s\n", iso(svc->nowUtc(monoMs())).c_str(), svc->trust(),
                svc->rtcPresent() ? "present" : "not found");
}

void tick() {
  if (!svc) return;
  svc->tick(monoMs());
  bool pending;
  uint64_t u, at;
  portENTER_CRITICAL(&ntpMux);
  pending = ntpPending;
  u = ntpUtcMs;
  at = ntpAtMs;
  ntpPending = false;
  portEXIT_CRITICAL(&ntpMux);
  if (pending && ntpDisabled) pending = false;  // a reply already in flight when ntpoff was sent
  if (pending) {
    uint32_t before = svc->nowUtc(monoMs());
    svc->onNtp(u, at, monoMs());
    Serial.printf("[time] NTP result %s (clock was %s)\n", iso((uint32_t)(u / 1000)).c_str(), iso(before).c_str());
  }
  publish();
  serveRequest();
  if (monoMs() - pageAtMs >= 5000) refreshPage();
  if (!ntpDisabled && !sntpStarted && WiFi.status() == WL_CONNECTED) startSntp();
}

Stamp stamp() {
  uint64_t m = monoMs();
  Stamp s;
  s.uptimeS = (uint32_t)(m / 1000);
  portENTER_CRITICAL(&snapMux);
  if (snapKnown) {
    s.utc = (uint32_t)((snapUtcMs + (m - snapMonoMs)) / 1000);
    s.trust = snapTrust;
  }
  portEXIT_CRITICAL(&snapMux);
  return s;
}

uint32_t nowUtc() { return stamp().utc; }

SetResult setByUser(uint32_t utc) {
  SetResult r = svc->setByUser(utc, monoMs());
  publish();
  return r;
}

bool handleCommand(const String& line, Print& out) {
#if YM_PROTOTYPE
  if (!svc) return false;
  if (line == "rtcstatus") {
    printStatus(out);
  } else if (line.startsWith("settime ")) {
    uint32_t utc = (uint32_t)strtoul(line.c_str() + 8, nullptr, 10);
    SetResult r = setByUser(utc);
    const char* msg = r == SetResult::Ok ? "OK"
                      : r == SetResult::Invalid ? "rejected: earlier than firmware build or after 2099 (Unix UTC seconds)"
                      : r == SetResult::NtpWins ? "rejected: time already confirmed by NTP in this boot"
                                                : "system clock set, but writing the RTC failed";
    out.printf("[time] settime %s: %s\n", iso(utc).c_str(), msg);
  } else if (line == "ntpoff") {
    applyNtp(false, nullptr);
    out.println("[time] NTP off (saved; 'ntpon' to enable)");
  } else if (line == "ntpon") {
    applyNtp(true, nullptr);
    out.println(WiFi.status() == WL_CONNECTED ? "[time] NTP on, request sent" : "[time] NTP on, waits for Wi-Fi");
  } else if (line == "ntpsync") {
    if (ntpDisabled) {
      out.println("[time] ntpsync: NTP is off ('ntpon' first)");
    } else if (WiFi.status() != WL_CONNECTED) {
      out.println("[time] ntpsync: no Wi-Fi connection");
    } else {
      startSntp();
      out.printf("[time] ntpsync: request sent to %s\n", ntpServer);
    }
  } else if (line == "rtctemp") {
    int16_t c = 0;
    if (svc->readTempCenti(c)) out.printf("[time] RTC temperature %d.%02d C\n", c / 100, abs(c % 100));
    else out.println("[time] RTC temperature: not available");
  } else if (line.startsWith("rtcprobe ")) {
    long s = strtol(line.c_str() + 9, nullptr, 10);
    if (s < 10 || s > 3600) {
      out.println("[time] rtcprobe: 10..3600 s");
    } else {
      storage::settings().setNum(ysettings::Key::RtcProbeS, (int32_t)s);
      svc->setProbeIntervalS((uint32_t)s);
      out.printf("[time] RTC probe interval %ld s (saved)\n", s);
    }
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

}  // namespace time_svc
