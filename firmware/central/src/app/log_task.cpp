#include "log_task.h"

#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/semphr.h>

#include <atomic>
#include <vector>

#include "../app_config.h"
#include "../core/daily_summary.h"
#include "../core/event_log.h"
#include "../core/log_query.h"
#include "../platform/littlefs_seg_store.h"
#include "event_text.h"
#include "messages.h"
#include "rtos.h"
#include "storage.h"
#include "time_svc.h"

using namespace ylog;

namespace log_task {
namespace {

LittleFsSegStore segStore("/log");
LittleFsSegStore sumStore("/sum");
ysum::SummaryLog summary(sumStore);
bool summaryOk = false;
EventLog* elog = nullptr;  // created in begin(): needs storage to be up
std::atomic<uint8_t> profile{PROFILE_WORK};
AnchorIndex anchors;  // under mtx
ByteWindow bytesWindow;
SemaphoreHandle_t mtx = nullptr;
std::atomic<uint32_t> dropped{0};
std::atomic<bool> flushRequested{false};
std::atomic<uint32_t> writeErrs{0};  // copy for the self-test, read without the log lock (D99)
std::atomic<int> writers{0};  // flash writes in progress (network update waits for none, D91)
struct Writing {
  Writing() { ++writers; }
  ~Writing() { --writers; }
};
uint32_t lastFlushMs = 0;
// Channels v2 (D111): ALARM_* edges of this boot by source and the newest stored seq, both under mtx, so "chv.o"
// and "lh" describe the same moment; the time of the last stored record (any task) for the life sign.
ysens::EdgeSet edges;
uint32_t lastSeq = 0;
portMUX_TYPE appendMux = portMUX_INITIALIZER_UNLOCKED;
uint64_t lastAppendAt = 0;

struct Lock {
  Lock() { xSemaphoreTake(mtx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(mtx); }
};

uint32_t rnd() { return esp_random(); }

void write(const LogEventInput& ev, const Stamp& when) {
  uint32_t seq = 0;  // 0 = not stored (log unavailable)
  bool store = storedInProfile(ev.type, profile.load());
  if (elog && store) {
    Lock l;
    uint32_t off;
    uint8_t tr;
    store = storedInProfile(ev.type, profile.load(), anchors.find((uint16_t)storage::bootId(), off, tr));
    if (store) seq = elog->append(ev, when);
    writeErrs = elog->writeErrors();
    if (seq) {
      lastSeq = seq;
      edges.apply(ev.type, ev.flags, ev.source);
      uint64_t now = (uint64_t)(esp_timer_get_time() / 1000);
      portENTER_CRITICAL(&appendMux);
      lastAppendAt = now;
      portEXIT_CRITICAL(&appendMux);
    }
    if (store && ev.type == EV_TIME_ANCHOR) anchors.add((uint16_t)storage::bootId(), (uint32_t)ev.valueI32(), when.trust);
  }
  String text = eventText(ev.type, ev.severity, ev.source, ev.data, ev.flags);
  if (ev.flags & LF_SIM) text = "[sim] " + text;
  String id = store ? String(seq) : String("-");  // "-": not stored in the work profile
  if (ev.type == EV_ALARM_RAISED && (ev.flags & LF_REFERENCE))  // stand check of G1 (D111 section 12.1)
    text += " [REFERENCE at uptime " + String((unsigned long)(esp_timer_get_time() / 1000000)) + " s]";
  if (when.utc) Serial.printf("[EVENT %s] %s | %s t%u\n", id.c_str(), text.c_str(), time_svc::iso(when.utc).c_str(), when.trust);
  else Serial.printf("[EVENT %s] %s\n", id.c_str(), text.c_str());
}

void flush() {
  if (!elog) return;
  Writing w;
  Lock l;
  if (elog->pending() && !elog->flush()) Serial.println("WARNING: event log write failed");
  writeErrs = elog->writeErrors();
  lastFlushMs = millis();
}

}  // namespace

bool begin(uint32_t deviceId) {
  mtx = xSemaphoreCreateMutex();
  if (!mtx) return false;
  bool formatted = false;
  if (!LittleFsSegStore::mount(formatted) || !segStore.ensureDir()) {
    Serial.println("ERROR: LittleFS mount/format failed; event log unavailable");
    return false;
  }
  profile = (uint8_t)storage::settings().getNum(ysettings::Key::LogProfile);
  summaryOk = sumStore.ensureDir() && summary.begin();
  if (!summaryOk) Serial.println("WARNING: daily summary journal unavailable");
  static EventLog instance(segStore, storage::mainKv());
  elog = &instance;
  LogConfig c;
  c.deviceId = deviceId;
  c.bootId = (uint16_t)storage::bootId();
  c.random32 = rnd;
  c.clock = time_svc::stamp;
  if (!elog->begin(c)) {
    Serial.println("ERROR: event log recovery failed");
    return false;
  }
  if (formatted) {
    Serial.println("LittleFS was formatted: starting a new log epoch");
    elog->clear();
  }
  elog->forEach(0, [](const LogRecord& r, void*) {
    if (r.type == EV_TIME_ANCHOR) anchors.add(r.bootId, getU32(r.data), r.timeTrust());
    lastSeq = r.seq;
    return true;
  }, nullptr);
  printStats(Serial);
  Serial.printf("[log] time anchors of %u boot(s) indexed\n", (unsigned)anchors.size());
  lastFlushMs = millis();
  return true;
}

bool post(const LogEventInput& ev) { return postAt(ev, time_svc::stamp()); }

bool postAt(const LogEventInput& ev, const Stamp& when) {
  LogItem it{ev, when};
  if (!rtos::qLog || xQueueSend(rtos::qLog, &it, 0) != pdTRUE) {
    ++dropped;
    return false;
  }
  return true;
}

void taskFn(void*) {
  rtos::watchdogSubscribe();
  LogItem it;
  for (;;) {
    rtos::watchdogFeed();
    bool urgent = false;
    if (xQueueReceive(rtos::qLog, &it, pdMS_TO_TICKS(500)) == pdTRUE) {
      write(it.ev, it.when);
      urgent = it.ev.severity >= SEV_ALARM;
    }
    if (uint32_t n = dropped.exchange(0))
      write(LogEventInput::make(EV_LOG_DROPPED, SEV_WARN).count(n), time_svc::stamp());

    bool requested = flushRequested.load();
    if (requested) {  // drain whatever is queued, then write everything
      while (xQueueReceive(rtos::qLog, &it, 0) == pdTRUE) write(it.ev, it.when);
    }
    size_t pend = 0;
    if (elog) {
      Lock l;
      pend = elog->pending();
    }
    if (pend && (urgent || requested || pend >= 64 || millis() - lastFlushMs >= cfg::kLogFlushMs)) flush();
    if (requested) flushRequested = false;
    bytesWindow.update(millis(), segStore.bytesWritten());
  }
}

bool flushNow(uint32_t timeoutMs) {
  if (!elog) return false;
  flushRequested = true;
  uint32_t start = millis();
  while (flushRequested.load()) {
    if (millis() - start >= timeoutMs) return false;
    rtos::watchdogFeed();
    delay(10);
  }
  return true;
}

uint32_t scan(uint32_t fromSeq, uint32_t maxRecords, ScanFn cb, void* ctx) {
  if (!elog) return 0;
  struct Ctx {
    ScanFn cb;
    void* ctx;
    uint32_t left, next;
    bool stopped;
  } c{cb, ctx, maxRecords, 0, false};
  Lock l;
  elog->forEach(fromSeq, [](const LogRecord& r, void* p) {
    Ctx& c = *static_cast<Ctx*>(p);
    c.next = r.seq + 1;
    if (!c.cb(r, recordTime(r, anchors), c.ctx)) {
      c.stopped = true;
      return false;
    }
    return --c.left > 0;
  }, &c);
  if (c.stopped || c.left > 0) return 0;  // callback stopped, or end of the log
  return c.next;
}

uint32_t scanBack(uint32_t beforeSeq, uint32_t maxRecords, RecordFn cb, void* ctx) {
  if (!elog || !maxRecords) return 0;
  struct Ctx {
    RecordFn cb;
    void* ctx;
    uint32_t left, next;
    bool stopped;
  } c{cb, ctx, maxRecords, 0, false};
  Lock l;
  if (!beforeSeq) beforeSeq = elog->nextSeq();
  elog->forEachBack(beforeSeq, [](const LogRecord& r, void* p) {
    Ctx& c = *static_cast<Ctx*>(p);
    c.next = r.seq;
    if (!c.cb(r, c.ctx)) {
      c.stopped = true;
      return false;
    }
    return --c.left > 0;
  }, &c);
  if (c.stopped || c.left > 0 || c.next <= 1) return 0;
  return c.next;
}

bool writeHealth(uint32_t& writeErrors) {
  writeErrors = writeErrs.load();
  return elog != nullptr;
}

PageStats pageStats() {
  PageStats p = {};
  if (!elog) return p;
  {
    Lock l;
    p.log = elog->stats();
  }
  p.available = true;
  p.capacityBytes = (uint32_t)segStore.capacityBytes();
  p.bytesSinceBoot = segStore.bytesWritten();
  p.bytes24h = bytesWindow.last24h(p.bytesSinceBoot);
  p.fullDay = bytesWindow.full();
  p.profile = profile.load();
  p.summaries = summary.count();
  return p;
}

SyncInfo syncInfo() {
  SyncInfo i = {};
  if (!elog) return i;
  Lock l;
  i.epoch = elog->epoch();
  i.sentSeq = elog->sentSeq();
  i.unsent = elog->unsent();
  uint32_t n = elog->segmentCount(), max = elog->maxSegments();
  i.usedPct = max ? (uint8_t)(n * 100 / max) : 0;
  return i;
}

size_t readPacked(uint32_t afterSeq, size_t max, uint8_t* out, uint32_t& firstSeq, uint32_t& lastSeq) {
  firstSeq = lastSeq = 0;
  if (!elog || !max) return 0;
  struct C {
    uint8_t* out;
    size_t n, max;
    uint32_t first, last;
  } c{out, 0, max, 0, 0};
  {
    Lock l;
    elog->forEach(afterSeq + 1, [](const LogRecord& r, void* p) {
      C& c = *static_cast<C*>(p);
      packRecord(r, c.out + c.n * kRecordSize);
      if (!c.n) c.first = r.seq;
      c.last = r.seq;
      return ++c.n < c.max;
    }, &c);
  }
  firstSeq = c.first;
  lastSeq = c.last;
  return c.n;
}

bool markSent(uint32_t seq) {
  if (!elog) return false;
  Lock l;
  return elog->markSent(seq);
}

bool writing() { return writers.load() > 0 || flushRequested.load(); }

bool clearLog() {
  if (!elog) return false;
  flushNow(2000);
  Writing w;
  Lock l;
  bool ok = elog->clear();
  edges.clear();
  lastSeq = 0;
  elog->forEach(0, [](const LogRecord& r, void*) {
    lastSeq = r.seq;
    return true;
  }, nullptr);
  return ok;
}

void edgeState(ysens::EdgeSet& out, uint32_t& lh) {
  if (!elog) {
    out.clear();
    lh = 0;
    return;
  }
  Lock l;
  out = edges;
  lh = lastSeq;
}

uint64_t lastAppendMs() {
  portENTER_CRITICAL(&appendMux);
  uint64_t t = lastAppendAt;
  portEXIT_CRITICAL(&appendMux);
  return t;
}

bool setLogPct(uint8_t pct) {
  if (!elog) return false;
  bool ok;
  {
    Lock l;
    ok = elog->setLogPct(pct);
  }
  if (ok) post(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_LOG));
  return ok;
}

bool appendSummary(const ysum::DayRecord& r) {
  if (!summaryOk) return false;
  Writing w;
  Lock l;
  return summary.append(r);
}

void readSummaries(std::vector<ysum::DayRecord>& out) {
  out.clear();
  if (!summaryOk) return;
  Lock l;
  summary.readAll(out);
}

uint8_t getProfile() { return profile.load(); }

bool setProfile(uint8_t p) {
  if (p > PROFILE_DEBUG) return false;
  if (p == profile.load()) return true;
  if (!storage::settings().setNum(ysettings::Key::LogProfile, p)) return false;
  profile = p;
  post(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_LOG));
  return true;
}

void printFlashStats(Print& out) {
  out.printf("[flash] log on LittleFS: %lu segment(s) created, %lu append(s), %lu bytes since boot\n",
             (unsigned long)segStore.creates(), (unsigned long)segStore.appends(), (unsigned long)segStore.bytesWritten());
  out.printf("[flash] log reads since boot: %lu call(s), %lu bytes\n", (unsigned long)segStore.reads(),
             (unsigned long)segStore.bytesRead());
  out.printf("[flash] daily summaries: %lu record(s) stored, %lu bytes written since boot\n",
             (unsigned long)summary.count(), (unsigned long)sumStore.bytesWritten());
}

void printStats(Print& out) {
  if (!elog) {
    out.println("[log] not available");
    return;
  }
  LogStats s;
  {
    Lock l;
    s = elog->stats();
  }
  out.printf("[log] epoch %08lX | segments %lu/%lu (log_pct %u%%) | next seq %lu | sent up to %lu | unsent %lu | pending %lu\n",
             (unsigned long)s.epoch, (unsigned long)s.segments, (unsigned long)s.maxSegments, (unsigned)s.logPct,
             (unsigned long)s.nextSeq, (unsigned long)s.sentSeq, (unsigned long)s.unsent, (unsigned long)s.pending);
  out.printf("[log] profile %s (debug-class events %s)\n", profile.load() == PROFILE_WORK ? "work" : "debug",
             profile.load() == PROFILE_WORK ? "not stored" : "stored");
  out.printf("[log] at boot: removed torn %lu, removed stale %lu, foreign %lu | since boot: overwritten unsent %lu, write errors %lu\n",
             (unsigned long)s.removedTorn, (unsigned long)s.removedStale, (unsigned long)s.foreignSegments,
             (unsigned long)s.overwrittenUnsent, (unsigned long)s.writeErrors);
}

}  // namespace log_task
