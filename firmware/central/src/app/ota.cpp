#include "ota.h"

#include <Update.h>
#include <WebServer.h>
#include <esp_app_desc.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/semphr.h>
#include <mbedtls/sha256.h>

#include <atomic>

#include "../app_config.h"
#include "../core/net_update.h"
#include "../core/ota_stream.h"
#include "../platform/ecdsa_p256.h"
#include "../platform/https_transport.h"
#include "cloud.h"
#include "health.h"
#include "log_task.h"
#include "ota_keys.h"
#include "rtos.h"
#include "sensors.h"
#include "storage.h"
#include "time_svc.h"
#include "web_ui.h"
#include "wifi_mgr.h"

using namespace ylog;
using namespace yota;
using ysettings::Key;

// The core confirms a new image by itself before setup() unless the sketch says it will (DESIGN_NOTES.md D64).
// initArduino() calls this just before it opens "nvs" itself: open it first, so that an unusable "nvs" is erased
// alone and the core does not erase the first NVS partition, nvs_sec (D114, 3.6.3).
extern "C" bool verifyRollbackLater() {
  storage::openEarly();
  return true;
}

namespace ota {
namespace {

// ---------- device side of the pipeline ----------

struct UpdateFlash : FlashSink {
  bool begin(uint32_t size) override { return Update.begin(size, U_FLASH); }
  bool write(const uint8_t* d, size_t n) override { return Update.write(const_cast<uint8_t*>(d), n) == n; }
  bool end() override { return Update.end(true); }  // validates the image and makes it the boot partition
  void abort() override { Update.abort(); }
};

struct MbedSha : Hasher {
  mbedtls_sha256_context c;
  void start() override {
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
  }
  void update(const uint8_t* d, size_t n) override { mbedtls_sha256_update(&c, d, n); }
  void finish(uint8_t out[32]) override {
    mbedtls_sha256_finish(&c, out);
    mbedtls_sha256_free(&c);
  }
};

int32_t verifySig(uint8_t keyId, const uint8_t* data, size_t len, const uint8_t sig[64], void*) {
  bool empty = true;
  for (uint8_t b : kOtaKeys[keyId]) empty &= b == 0;
  if (empty) return REJ_KEY;
  uint8_t h[32];
  ecdsa_p256::sha256(data, len, h);
  return ecdsa_p256::verify(kOtaKeys[keyId], h, sig) ? REJ_NONE : REJ_SIGNATURE;
}

// ESP32 image (0xE9), app descriptor magic, same build system project as the running firmware.
bool imageOk(const uint8_t* head, size_t len, void*) {
  const esp_app_desc_t* mine = esp_app_get_description();
  return len >= kImageHead && head[0] == 0xE9 && getU32(head + 32) == ESP_APP_DESC_MAGIC_WORD &&
         strncmp((const char*)head + 80, mine->project_name, 32) == 0;
}

UpdateFlash flash;
MbedSha pageHash, netHash, fileHash;
// Update (the Arduino flash writer) serves one update at a time: 0 free, 1 page upload, 2 server download.
std::atomic<int> owner{0};
bool claim(int who) {
  int z = 0;
  return owner.compare_exchange_strong(z, who);
}
void release(int who) { owner.compare_exchange_strong(who, 0); }

StreamConfig streamConfig(Hasher& h) {
  const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
  StreamConfig c;
  c.running = YM_FW_VERSION;
  c.partitionSize = next ? next->size : 0;
  c.verify = verifySig;
  c.imageOk = imageOk;
  c.flash = &flash;
  c.hash = &h;
  return c;
}

// ---------- pacing of transfers (D95) ----------
// After every received block the receiving task (t_web for the page, t_sync for the server) sleeps one tick, so the
// lower-priority supervisor (loopTask, on the watchdog) gets the CPU. Measured: longest stretch between two pauses
// and the longest supervisor gap during the transfer.
struct Pace {
  int64_t startUs = 0, lastUs = 0;
  uint32_t maxRunUs = 0, blocks = 0;
  uint64_t bytes = 0;
};
Pace pace;

void paceStart() {
  pace = Pace();
  pace.startUs = pace.lastUs = esp_timer_get_time();
  health::loopGapMaxMs(true);
}

void paceBlock(size_t n, bool feed) {
  int64_t now = esp_timer_get_time();
  uint32_t run = (uint32_t)(now - pace.lastUs);
  if (run > pace.maxRunUs) pace.maxRunUs = run;
  pace.bytes += n;
  ++pace.blocks;
  if (feed) rtos::watchdogFeed();
  vTaskDelay(1);
  pace.lastUs = esp_timer_get_time();
}

void paceReport(const char* what) {
  if (!pace.blocks) return;
  float s = (esp_timer_get_time() - pace.startUs) / 1e6f;
  Serial.printf("[ota] %s: %lu bytes in %.1f s (%lu blocks); longest run without a pause %lu ms; "
                "supervisor gap max %lu ms\n", what, (unsigned long)pace.bytes, s, (unsigned long)pace.blocks,
                (unsigned long)(pace.maxRunUs / 1000), (unsigned long)health::loopGapMaxMs(false));
  pace.blocks = 0;
}

SemaphoreHandle_t mtx;  // lastResult and the snapshot for the page
struct Lock {
  Lock() { xSemaphoreTake(mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(mtx); }
};
String lastResult;  // for the page

void setResult(const String& s) {
  Lock l;
  lastResult = s;
}

// ---------- page upload ----------

struct PageUpload {
  bool active = false;  // a request with a file is running
  bool done = false;    // image written
  int32_t reject = REJ_NONE;
  char version[17] = {};
};
PageUpload up;
OtaStream page;
WebServer* srv = nullptr;
bool pendingVerify = false;  // this image waits for its self-test
bool resolved = false;

// Why a new firmware was not confirmed, for the page (D110); not sent to the server. While waiting, the firmware
// keeps in ym-ota its version (pend_ver), the conditions still missing (pend_mask) and the reason of a restart it
// asked for itself (pend_why). The firmware that starts next and finds pend_ver of another version knows that the
// new one ended its run without a decision and adds the reset reason (power, crash, watchdog...).
const char* kOtaNs = "ym-ota";
const char* kPendVer = "pend_ver";
const char* kPendMask = "pend_mask";
const char* kPendWhy = "pend_why";
const char* kNoteKey = "rb_note";
const char* kNoteVer = "rb_note_v";
String rbNote, rbNoteVer;  // the last note and the version it is about
uint32_t pendMask = 0;
bool pendStored = false;
bool pendFromServer = false;  // this unconfirmed image came from the server: it also waits for a heartbeat
bool noteFresh = false;       // the note was made at this start
uint32_t lastPendPrintMs = 0;

yota::RunEnd runEndOf(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return yota::RunEnd::PowerLost;
    case ESP_RST_BROWNOUT: return yota::RunEnd::Brownout;
    case ESP_RST_PANIC: return yota::RunEnd::Crash;
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return yota::RunEnd::Watchdog;
    case ESP_RST_SW: return yota::RunEnd::Restart;
    case ESP_RST_EXT: return yota::RunEnd::ResetButton;
    case ESP_RST_USB: return yota::RunEnd::Usb;
    default: return yota::RunEnd::Unknown;
  }
}

void saveNote(const char* ver, const std::string& note) {
  ykv::KvStore& kv = storage::mainKv();
  kv.setStr(kOtaNs, kNoteKey, note.c_str());
  kv.setStr(kOtaNs, kNoteVer, ver);
  rbNote = note.c_str();
  rbNoteVer = ver;
  noteFresh = true;
  Serial.printf("[ota] %s: %s\n", ver, note.c_str());
}

void clearPending() {
  ykv::KvStore& kv = storage::mainKv();
  kv.erase(kOtaNs, kPendVer);
  kv.erase(kOtaNs, kPendMask);
  kv.erase(kOtaNs, kPendWhy);
}

// At start: the note kept from before, and a note for a new firmware that ended its run without a decision.
// selfPending: this image waits for its own confirmation, so a pend_ver of another version is stale (left by a
// rollback to firmware before 3.5.16, which does not read it) and the reset reason is not about it: dropped.
void loadNotes(bool selfPending) {
  ykv::KvStore& kv = storage::mainKv();
  char b[384] = "";  // the longest note is about 280 characters
  if (kv.getStr(kOtaNs, kNoteKey, b, sizeof(b))) rbNote = b;
  b[0] = 0;
  if (kv.getStr(kOtaNs, kNoteVer, b, sizeof(b))) rbNoteVer = b;
  char ver[24] = "";
  if (!kv.getStr(kOtaNs, kPendVer, ver, sizeof(ver)) || !ver[0] || strcmp(ver, YM_FW_VERSION) == 0) return;
  if (selfPending) {
    clearPending();
    return;
  }
  uint32_t mask = 0;
  bool checked = kv.getU32(kOtaNs, kPendMask, mask);
  char why[64] = "";
  kv.getStr(kOtaNs, kPendWhy, why, sizeof(why));
  saveNote(ver, yota::rollbackNote(yota::RB_DID_NOT_START, runEndOf(esp_reset_reason()), checked, mask, why));
  clearPending();
}

void reportReject(int32_t code) {
  up.reject = code;
  log_task::post(LogEventInput::make(EV_OTA_REJECTED, SEV_WARN).value(code));
  setResult(String("rejected: ") + rejectText(code));
  Serial.printf("[ota] rejected: %s\n", rejectText(code));
}

void pageFeed(const uint8_t* d, size_t n) {
  if (up.reject || !up.active) return;
  bool had = page.manifestDone();
  if (int32_t r = page.feed(d, n)) {
    release(1);
    reportReject(r);
    return;
  }
  if (!had && page.manifestDone())
    Serial.printf("[ota] signature OK: version %s, %lu bytes\n", page.manifest().version,
                  (unsigned long)page.manifest().size);
}

void pageFinish() {
  if (up.reject || !up.active) return;
  int32_t r = page.finish();
  release(1);
  if (r) {
    reportReject(r);
    return;
  }
  storage::settings().setStr(Key::OtaPrevVer, YM_FW_VERSION);
  storage::settings().setNum(Key::OtaPending, 1);
  log_task::post(LogEventInput::make(EV_OTA_APPLIED).value(0));
  snprintf(up.version, sizeof(up.version), "%s", page.manifest().version);
  setResult(String("installed ") + up.version + ", restarting");
  up.done = true;
  Serial.printf("[ota] installed %s from the page, restarting\n", up.version);
}

bool upForbidden = false;  // this upload failed the page check (D103): its data is dropped, onDone answers 403

void onUpload() {
  HTTPUpload& u = srv->upload();
  rtos::watchdogFeed();
  if (u.status == UPLOAD_FILE_START) upForbidden = !web_ui::allowWrite(false);
  if (upForbidden) {
    if (u.status == UPLOAD_FILE_WRITE) paceBlock(u.currentSize, true);
    return;
  }
  if (u.status == UPLOAD_FILE_START) {
    paceStart();
    up = PageUpload();
    up.active = true;
    log_task::post(LogEventInput::make(EV_OTA_STARTED));
    Serial.printf("[ota] receiving %s\n", u.filename.c_str());
    if (!claim(1)) {
      reportReject(REJ_BUSY);  // a download from the server is running
      return;
    }
    page.start(streamConfig(pageHash));
  } else if (u.status == UPLOAD_FILE_WRITE) {
    pageFeed(u.buf, u.currentSize);  // after a reject the rest of the file is still received (and paced)
    paceBlock(u.currentSize, true);
  } else if (u.status == UPLOAD_FILE_END) {
    pageFinish();
    paceReport("page upload");
  } else if (u.status == UPLOAD_FILE_ABORTED) {
    if (up.active && !up.reject) {
      page.abort(REJ_INCOMPLETE);
      release(1);
      reportReject(REJ_INCOMPLETE);
    }
    paceReport("page upload (aborted)");
  }
}

void onDone() {
  if (!web_ui::allowWrite(true)) return;
  if (!up.active) {
    srv->send(400, "text/plain", "No file received.");
    return;
  }
  up.active = false;
  if (!up.done || up.reject) {
    String r;
    {
      Lock l;
      r = lastResult;
    }
    srv->send(400, "text/plain", "Update " + r + ". Nothing was changed.");
    return;
  }
  srv->send(200, "text/plain", String("Installed version ") + up.version +
                                   ". The central restarts now and keeps it only if its self-test passes; the page reloads in 20 s.");
  health::requestRestart("firmware update installed");
}

// ---------- update from the server ----------

NetUpdate net;  // used by t_sync (heartbeat, download) and loopTask (confirmation): under NetLock
// NetLock is held for a whole download (TLS handshake, minutes of network I/O). It is a binary semaphore, not a
// FreeRTOS mutex (D99): inside TLS / lwIP t_sync briefly takes system mutexes and inherits the priority of tcpip
// (18) or Wi-Fi (23); FreeRTOS gives an inherited priority back only when the task holds no mutex at all, so a
// mutex held across the download kept t_sync at 18-23 for the 3-5 s of the handshake and starved the supervisor.
// The only other user is loopTask (confirmation), which never runs together with a download (netTick does
// nothing while a new image waits for its confirmation).
SemaphoreHandle_t netSem;  // given = free
std::atomic<TaskHandle_t> netOwner{nullptr};
int netDepth = 0;  // touched only by the owner
struct NetLock {
  NetLock() {
    TaskHandle_t me = xTaskGetCurrentTaskHandle();
    if (netOwner.load() != me) {
      xSemaphoreTake(netSem, portMAX_DELAY);
      netOwner = me;
    }
    ++netDepth;
  }
  ~NetLock() {
    if (--netDepth == 0) {
      netOwner = nullptr;
      xSemaphoreGive(netSem);
    }
  }
};
bool netReady = false;
char netBase[128] = "";
Confirmer confirmer(false);
NetStatus netSnap;  // under mtx, for the page
uint32_t offerUtc = 0;
std::atomic<bool> checkAsked{false};
uint32_t lastPumpMs = 0;

uint64_t nowMs() { return (uint64_t)esp_timer_get_time() / 1000; }

void snapshot() {
  NetStatus s;
  {
    NetLock n;
    s = net.status(nowMs());
  }
  Lock l;
  netSnap = s;
}

void conditions(SafeInput& o, void*) {
  wifi_mgr::State w = wifi_mgr::state();
  o.staConnected = w.staConnected;
  o.staUpMs = wifi_mgr::stationUpMs();
  o.rssi = wifi_mgr::rssi();
  o.timeTrust = time_svc::stamp().trust;
  sensors::Snapshot s = sensors::snapshot();
  bool run = false;
  for (bool p : s.pumpRunning) run |= p;
  uint32_t now = millis();
  if (run) lastPumpMs = now ? now : 1;
  o.pumpRunning = run;
  o.pumpIdleMs = lastPumpMs ? now - lastPumpMs : now;
  // Water blocks only when the sensor says wet; dry, no sensor or a faulty sensor do not (D91).
  o.wet = s.waterFitted && s.cfg.waterOn && s.water.measured && !s.water.fault &&
          s.water.state == ysens::WaterState::Wet;
  o.uptimeMs = now;
  o.logWriting = log_task::writing();
  o.manualUpload = owner.load() == 1;
  if (net.status(0).total) snapshot();  // download progress for the page (same task as the download)
}

struct PacedSink {
  ysync::ChunkSink sink;
  void* ctx;
};
bool pacedSink(const uint8_t* d, size_t n, void* c) {
  PacedSink& p = *static_cast<PacedSink*>(c);
  bool more = p.sink(d, n, p.ctx);
  cloud::markAlive();  // a slow download that still moves is not a stall (D114)
  paceBlock(n, false);  // t_sync is not on the watchdog; the pause lets loopTask run
  return more;
}

ysync::FetchResult fetch(const char* path, uint32_t from, ysync::ChunkSink sink, void* sinkCtx, void*) {
  if (!from) paceStart();
  PacedSink p{sink, sinkCtx};
  return cloud::fetchFirmware(path, from, pacedSink, &p);
}

#if YM_PROTOTYPE
// Prototype only: "dltest <https-url> [delay_ms]" downloads any HTTPS file in t_sync through the same paced path
// (SHA-256 only, nothing written) to measure pauses; delay_ms per block simulates a slow channel.
char testUrl[200] = "";
uint32_t testDelayMs = 0;
std::atomic<bool> testAsked{false};

void runDownloadTest() {
  String url = testUrl;
  int slash = url.indexOf('/', 8);
  HttpsTransport t;
  if (slash < 0 || !t.setBase(url.substring(0, slash).c_str())) {
    Serial.println("[dltest] need https://host/path");
    return;
  }
  struct Ctx {
    MbedSha h;
    uint32_t delayMs;
  } c;
  c.delayMs = testDelayMs;
  c.h.start();
  paceStart();
  ysync::FetchResult r = t.get(url.substring(slash).c_str(), "", "", 0, [](const uint8_t* d, size_t n, void* x) {
    Ctx& c = *static_cast<Ctx*>(x);
    c.h.update(d, n);
    cloud::markAlive();
    if (c.delayMs) vTaskDelay(pdMS_TO_TICKS(c.delayMs));
    paceBlock(n, false);
    return true;
  }, &c);
  uint8_t h[32];
  c.h.finish(h);
  Serial.printf("[dltest] HTTP %d, complete %s, %lu bytes, sha256 %02x%02x%02x%02x...\n", r.status,
                r.complete ? "yes" : "no", (unsigned long)r.bytes, h[0], h[1], h[2], h[3]);
  paceReport("dltest");
}
#endif

void netEvent(uint8_t type, int32_t value) {
  if (type == EV_OTA_REJECTED) log_task::post(LogEventInput::make(type, SEV_WARN).value(value));
  else if (type == EV_OTA_APPLIED) log_task::post(LogEventInput::make(type).value(value));
  else log_task::post(LogEventInput::make(type));
}

String reasonText(State st, int32_t r, const char* ver = "") {
  if (st == State::Rejected) return rejectText(r);
  if (st == State::RolledBack && rbNote.length() && rbNoteVer == ver) return rbNote;
  if (st == State::RolledBack)
    return r == RB_SELF_TEST ? "self-test did not pass" : r == RB_NO_HEARTBEAT ? "no heartbeat within 10 min"
                                                                              : "new firmware did not start";
  if (st == State::Failed)
    return r == FAIL_CONNECT ? "no connection to the server" : r == FAIL_HTTP ? "server refused the download"
           : r == FAIL_BROKEN ? "download broke off" : r == FAIL_URL ? "bad download address"
           : r == FAIL_REBOOT ? "restarted during the update" : "error";
  return "";
}

String resultText(const NetStatus& s) {
  if (s.state == State::Idle) return "";
  String t = String(s.stateVersion) + ": " + stateName(s.state);
  String r = reasonText(s.state, s.reason, s.stateVersion);
  if (r.length()) t += " (" + r + ")";
  return t;
}

String q(const char* s) {
  String o = "\"";
  for (; *s; ++s) {
    char c = *s;
    if (c == '"' || c == '\\') o += '\\';
    if ((unsigned char)c >= 0x20) o += c;
  }
  return o + "\"";
}

}  // namespace

void begin() {
  mtx = xSemaphoreCreateMutex();
  netSem = xSemaphoreCreateBinary();
  xSemaphoreGive(netSem);
  const esp_partition_t* run = esp_ota_get_running_partition();
  esp_ota_img_states_t s;
  pendingVerify = run && esp_ota_get_state_partition(run, &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY;
  bool pendingFlag = storage::settings().getNum(Key::OtaPending) != 0;
  char prev[20] = "";
  storage::settings().getStr(Key::OtaPrevVer, prev, sizeof(prev));

  NetDeps d;
  d.kv = &storage::mainKv();
  d.running = YM_FW_VERSION;
  d.base = netBase;
  d.fetch = fetch;
  d.stream = streamConfig(netHash);
  d.fileHash = &fileHash;
  d.conditions = conditions;
  d.clockMs = nowMs;
  d.event = netEvent;
  loadNotes(pendingVerify);
  netReady = net.begin(d);
  confirmer = Confirmer(net.pendingFromServer());
  pendFromServer = net.pendingFromServer();

  if (pendingVerify) {
    Serial.printf("[ota] new firmware on %s waits for its self-test%s (previous %s)\n", run->label,
                  net.pendingFromServer() ? " and the first heartbeat" : "", prev);
    lastResult = "new firmware, self-test pending";
    clearPending();
    storage::mainKv().setStr(kOtaNs, kPendVer, YM_FW_VERSION);
  } else if (pendingFlag) {
    // An update was installed but this is not it: the bootloader rolled back to us.
    if (esp_ota_get_last_invalid_partition()) {
      log_task::post(LogEventInput::make(EV_OTA_ROLLED_BACK, SEV_WARN));
      bool noted = noteFresh || (rbNote.length() && rbNoteVer != YM_FW_VERSION);
      lastResult = noted ? "last update " + rbNoteVer + " was rolled back: " + rbNote
                         : String("last update was rolled back");
      Serial.println("[ota] the last update failed its self-test and was rolled back");
    }
    storage::settings().setNum(Key::OtaPending, 0);
  }
  NetStatus ns = net.status(0);
  if (!lastResult.length() && ns.state != State::Idle) lastResult = resultText(ns);
  netSnap = ns;
}

bool pageUploadActive() { return owner.load() == 1; }

void attachServer(const char* baseUrl) { snprintf(netBase, sizeof(netBase), "%s", baseUrl ? baseUrl : ""); }

void onHeartbeat(const std::string& body) {
  Offer o;
  parseOffer(body, o);
  {
    NetLock n;
    net.setOffer(o);
    net.onHeartbeatAnswer(body);
  }
  checkAsked = false;
  offerUtc = time_svc::stamp().utc;
  snapshot();
}

std::string heartbeatOta() {
  if (!netReady) return std::string();
  NetLock n;
  return net.heartbeatOta();
}

void netTick() {
#if YM_PROTOTYPE
  if (testAsked.exchange(false)) runDownloadTest();
#endif
  if (!netReady) return;
  if (pendingVerify && !resolved) {  // the running firmware is not confirmed yet: nothing new
    snapshot();
    return;
  }
  if (!claim(2)) {  // a page upload runs
    snapshot();
    return;
  }
  Result r;
  {
    NetLock n;  // held for a whole download (minutes); not a mutex (see NetLock)
    r = net.tick(nowMs());
  }
  release(2);
  snapshot();
  NetStatus s;
  {
    Lock l;
    s = netSnap;
  }
  if (r != Result::None && r != Result::Waiting) paceReport("download from the server");
  if (r == Result::Installed) {
    storage::settings().setStr(Key::OtaPrevVer, YM_FW_VERSION);
    storage::settings().setNum(Key::OtaPending, 1);
    setResult(String("installed ") + s.stateVersion + " from the server, restarting");
    Serial.printf("[ota] installed %s from the server, restarting\n", s.stateVersion);
    health::requestRestart("firmware update from the server installed");
  } else if (r == Result::Failed) {
    setResult(resultText(s));
    Serial.printf("[ota] update from the server %s\n", resultText(s).c_str());
  } else if (r == Result::Paused) {
    Serial.printf("[ota] download of %s stopped: %s; trying again later\n", s.offer.version,
                  unsafeText(s.unsafe).c_str());
  }
}

void registerRoutes(WebServer& server) {
  srv = &server;
  server.on("/api/ota", HTTP_POST, onDone, onUpload);
  server.on("/api/ota", HTTP_GET, []() {
    srv->sendHeader("Cache-Control", "no-store");
    srv->send(200, "application/json", statusJson());
  });
  server.on("/api/ota/check", HTTP_POST, []() {
    if (!web_ui::allowWrite(true)) return;
    if (!cloud::syncEnabled()) {
      srv->send(409, "text/plain", "Sending to the server is off (Cloud screen).");
      return;
    }
    checkAsked = true;
    cloud::requestHeartbeat();
    srv->send(200, "text/plain", "Asking the server: the answer comes with the next heartbeat.");
  });
}

bool handleCommand(const String& line, Print& out) {
#if YM_PROTOTYPE
  if (line.startsWith("dltest ")) {
    String a = line.substring(7);
    a.trim();
    int sp = a.indexOf(' ');
    String url = sp < 0 ? a : a.substring(0, sp);
    testDelayMs = sp < 0 ? 0 : (uint32_t)a.substring(sp + 1).toInt();
    snprintf(testUrl, sizeof(testUrl), "%s", url.c_str());
    testAsked = true;
    out.printf("[dltest] queued for t_sync: %s, %lu ms per block\n", testUrl, (unsigned long)testDelayMs);
    return true;
  }
#else
  (void)line;
  (void)out;
#endif
  return false;
}

static bool slotSet(uint8_t i) {
  for (uint8_t b : kOtaKeys[i])
    if (b) return true;
  return false;
}

String statusJson() {
  const esp_partition_t* run = esp_ota_get_running_partition();
  const esp_partition_t* bad = esp_ota_get_last_invalid_partition();
  char prev[20] = "";
  storage::settings().getStr(Key::OtaPrevVer, prev, sizeof(prev));
  NetStatus n;
  String last;
  {
    Lock l;
    n = netSnap;
    last = lastResult;
  }
  int who = owner.load();
  String st = who == 1 ? "receiving" : n.total ? "downloading" : pendingVerify && !resolved ? "self-test pending" : "idle";
  const Offer& o = n.offer;
  String server = String("{\"answer\":") + (o.present ? "true" : "false") + ",\"available\":" +
                  (o.available ? "true" : "false") + ",\"allowed\":" + (o.allowed ? "true" : "false") +
                  ",\"version\":" + q(o.version) + ",\"size\":" + String(o.size) + ",\"at\":" + String(offerUtc) +
                  ",\"wait\":" + q(waitText(n.wait)) + ",\"unsafe\":" + q(unsafeText(n.unsafe).c_str()) +
                  ",\"state\":\"" + stateName(n.state) + "\",\"stateVersion\":" + q(n.stateVersion) +
                  ",\"reason\":" + String(n.reason) + ",\"result\":" + q(resultText(n).c_str()) +
                  ",\"fails\":" + String(n.fails) + ",\"retryInS\":" + String(n.retryInS) + ",\"received\":" +
                  String(n.received) + ",\"total\":" + String(n.total) + ",\"bad\":" + q(n.bad) +
                  ",\"report\":{\"open\":" + (n.reportOpen ? "true" : "false") + ",\"sent\":" +
                  String(n.reportSent) + ",\"acked\":" + (n.reportAcked ? "true" : "false") + "}" +
                  ",\"checking\":" + (checkAsked ? "true" : "false") + ",\"sync\":" +
                  (cloud::syncEnabled() ? "true" : "false") + "}";
  String crash = health::lastCrash();
  return String("{\"running\":\"") + (run ? run->label : "?") + "\",\"version\":\"" YM_FW_VERSION "\",\"state\":\"" + st +
         "\",\"previous\":\"" + prev + "\",\"lastInvalid\":\"" + (bad ? bad->label : "") + "\",\"last\":" +
         q(last.c_str()) + ",\"keys\":[" + (slotSet(0) ? "true" : "false") + "," + (slotSet(1) ? "true" : "false") +
         "],\"crash\":" + q(crash.c_str()) + ",\"server\":" + server + "}";
}

void noteRestart(const char* why) {
  if (pendingVerify && !resolved && why) storage::mainKv().setStr(kOtaNs, kPendWhy, why);
}

void onSelfTest(uint32_t fail, bool network, uint32_t uptimeMs, const char* optionalMissing) {
  if (!pendingVerify || resolved) return;
  uint32_t mask = fail;
  if (!network) mask |= yota::PB_NETWORK;
  if (pendFromServer && !cloud::heartbeatsOk()) mask |= yota::PB_HEARTBEAT;
  if (!pendStored || mask != pendMask) {  // kept for the firmware that starts next, if this run ends now
    storage::mainKv().setU32(kOtaNs, kPendMask, mask);
    pendStored = true;
    pendMask = mask;
  }
  if (!lastPendPrintMs || uptimeMs - lastPendPrintMs >= 30000) {  // USB log, every 30 s until confirmed
    lastPendPrintMs = uptimeMs;
    std::string w = yota::pendingText(mask);
    Serial.printf("[ota] not confirmed yet, uptime %lu s; waiting for: %s; optional devices missing: %s\n",
                  (unsigned long)(uptimeMs / 1000), w.empty() ? "nothing (confirming)" : w.c_str(),
                  optionalMissing && optionalMissing[0] ? optionalMissing : "none");
  }
  bool passed = (fail == 0) && network;
  ConfirmInput in;
  in.selfTestOk = passed;
  in.uptimeMs = uptimeMs;
  in.staConnected = wifi_mgr::state().staConnected;
  in.syncOn = cloud::syncEnabled();
  in.heartbeatsOk = cloud::heartbeatsOk();
  int32_t why = 0;
  Verdict v = confirmer.step(in, why);
  if (v == Verdict::Wait) return;
  resolved = true;
  NetLock n;
  bool fromServer = net.pendingFromServer();
  if (v == Verdict::Confirm) {
    esp_ota_mark_app_valid_cancel_rollback();
    storage::settings().setNum(Key::OtaPending, 0);
    clearPending();
    if (fromServer) net.confirmed();
    log_task::post(LogEventInput::make(EV_OTA_CONFIRMED));
    setResult(fromServer ? "new firmware from the server confirmed" : "new firmware confirmed");
    Serial.printf("[ota] new firmware confirmed%s\n", !fromServer ? ""
                                                    : in.heartbeatsOk ? " (self-test and heartbeat)"
                                                                      : " (self-test; no station for 10 min)");
    snapshot();
    return;
  }
  Serial.printf("[ota] %s: rolling back to the previous firmware\n",
                why == RB_NO_HEARTBEAT ? "no heartbeat within 10 min" : "self-test did not pass in time");
  if (fromServer) net.rollingBack(why);
  saveNote(YM_FW_VERSION, yota::rollbackNote(why, yota::RunEnd::Unknown, true, pendMask, ""));
  clearPending();  // the decision is ours: the firmware that starts next must not replace the note
  log_task::flushNow(2000);
  Serial.flush();
  esp_ota_mark_app_invalid_rollback_and_reboot();
}

}  // namespace ota
