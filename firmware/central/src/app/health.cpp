#include "health.h"

#include <Arduino.h>
#include <esp_app_desc.h>
#include <esp_core_dump.h>
#include <esp_partition.h>
#include <esp_timer.h>
#include <freertos/semphr.h>

#include <atomic>

#include "../app_config.h"
#include "../core/crash_dump.h"
#include "../core/sync_watch.h"
#include "cloud.h"
#include "log_task.h"
#include "ota.h"
#include "rtos.h"
#include "sensors.h"
#include "storage.h"
#include "time_svc.h"
#include "wifi_mgr.h"

namespace health {
namespace {

uint32_t startedMs = 0;
uint32_t lastReportMs = 0;
bool firstReportDone = false;
std::atomic<const char*> restartReason{nullptr};
String serialLine;
bool selfTestReported = false;
uint32_t lastSelfTestMs = 0;
uint32_t lastTickMs = 0;
std::atomic<uint32_t> loopGapMax{0};  // longest gap between two supervisor ticks (watchdog margin)
bool syncRestartAsked = false;
char crashBuf[160];                // written once in begin() (tasks already run), then published by crashSet
std::atomic<bool> crashSet{false};
void setCrash(const char* t) {
  snprintf(crashBuf, sizeof(crashBuf), "%s", t);
  crashSet.store(true, std::memory_order_release);
}

// Core dump left by a crash (or a task watchdog panic) before this start (D114): one CRASH_DUMP record, a line for
// the Update screen and the USB log, then the dump is erased. A blank partition is no dump (core/crash_dump.h, 3.6.3).
// Decode the PC with build/release-<version>/*.elf.
esp_core_dump_summary_t dumpSummary;  // ~200 bytes, read once

struct EspDump : ycrash::DumpSource {
  const esp_partition_t* part =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, nullptr);
  bool partitionFound() override { return part != nullptr; }
  bool readSizeWord(uint32_t& size) override { return esp_partition_read(part, 0, &size, sizeof(size)) == ESP_OK; }
  int32_t imageCheck() override { return (int32_t)esp_core_dump_image_check(); }
  bool summary(ycrash::Summary& s) override {
    if (esp_core_dump_get_summary(&dumpSummary) != ESP_OK) return false;
    static_assert(sizeof(dumpSummary.exc_task) < sizeof(s.task), "task name");
    static_assert(sizeof(dumpSummary.app_elf_sha256) < sizeof(s.elfSha), "ELF SHA prefix");
    memcpy(s.task, dumpSummary.exc_task, sizeof(dumpSummary.exc_task));
    memcpy(s.elfSha, dumpSummary.app_elf_sha256, sizeof(dumpSummary.app_elf_sha256));
    s.pc = dumpSummary.exc_pc;
    s.cause = dumpSummary.ex_info.exc_cause;
    s.btCorrupted = dumpSummary.exc_bt_info.corrupted;
    return true;
  }
  void erase() override { esp_core_dump_image_erase(); }
};

void readCrashDump() {
  using namespace ylog;
  EspDump src;
  char mine[17] = {};
  esp_app_get_elf_sha256(mine, sizeof(mine));
  ycrash::Report r = ycrash::readDump(src, mine);
  if (r.found == ycrash::Found::None) return;
  if (r.found == ycrash::Found::Unreadable) {
    log_task::post(LogEventInput::make(EV_CRASH_DUMP, SEV_WARN).crashDump(0, 0, CRASH_UNREADABLE));
    setCrash(r.line);
    Serial.printf("[health] core dump present but unreadable (size word 0x%08lx, err 0x%lx); erased\n",
                  (unsigned long)r.sizeWord, (unsigned long)r.err);
    return;
  }
  log_task::post(LogEventInput::make(EV_CRASH_DUMP, SEV_WARN, (uint32_t)rtos::taskNumber(r.s.task)).crashDump(r.s.pc, r.cause, r.bits));
  setCrash(r.line);
  Serial.printf("[health] crashed before this start: %s; dump ELF %s, this ELF %s; backtrace", r.line,
                r.s.elfSha[0] ? r.s.elfSha : "?", mine);
  for (uint32_t i = 0; i < dumpSummary.exc_bt_info.depth && i < 16; ++i)
    Serial.printf(" 0x%08lx", (unsigned long)dumpSummary.exc_bt_info.bt[i]);
  Serial.printf("%s\n", dumpSummary.exc_bt_info.corrupted ? " (corrupted)" : "");
}

// Self-test (FIRMWARE_ARCHITECTURE.md section 14). Returns the mask of failed required checks;
// info: bits of optional devices that are missing; network: station or AP up.
uint32_t selfTest(uint32_t& info, bool& network) {
  uint32_t fail = 0;
  if (!storage::nvsOk()) fail |= 1u << 0;
  if (!storage::secretsOk()) fail |= 1u << 1;
  uint32_t logErrors = 0;
  if (!log_task::writeHealth(logErrors) || logErrors) fail |= 1u << 2;
  if (rtos::missingTasks()) fail |= 1u << 3;
#if YM_FORCE_SELFTEST_FAIL
  fail |= 1u << 7;  // test build: proves that a failing image is rolled back
#endif
  info = 0;
  if (!time_svc::pageStatus().st.rtcPresent) info |= 1u << 4;
  sensors::Snapshot s = sensors::snapshot();
  if (s.adsVolt != ysens::Presence::Present) info |= 1u << 5;
  if (s.adsCurrent != ysens::Presence::Present) info |= 1u << 6;
  if (s.temps == 0) info |= 1u << 7;
  if (s.sht != ysens::Presence::Present) info |= 1u << 8;
  wifi_mgr::State w = wifi_mgr::state();
  network = w.staConnected || w.apActive;
  return fail;
}

String optionalMissing(uint32_t info) {
  const char* opt[] = {"RTC DS3231", "ADS1115 #1 (voltages)", "ADS1115 #2 (current)", "DS18B20", "SHT humidity"};
  String missing;
  for (int i = 0; i < 5; ++i)
    if (info & (1u << (i + 4))) missing += String(missing.length() ? ", " : "") + opt[i];
  return missing;
}

void reportSelfTest(uint32_t fail, uint32_t info, bool network) {
  const char* req[] = {"nvs", "nvs_sec", "log", "tasks", "", "", "", "forced failure (test build)"};
  Serial.printf("[selftest] %s | network %s\n", fail ? "FAILED" : "passed", network ? "up" : "not up yet");
  for (int i = 0; i < 8; ++i)
    if (fail & (1u << i)) Serial.printf("[selftest]   FAIL: %s\n", req[i]);
  String missing = optionalMissing(info);
  Serial.printf("[selftest]   not present (optional): %s\n", missing.length() ? missing.c_str() : "none");
  log_task::post(ylog::LogEventInput::make(ylog::EV_SELF_TEST, fail ? ylog::SEV_WARN : ylog::SEV_INFO).count(fail));
}

void pollSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      serialLine.trim();
      if (serialLine == "tasks") rtos::printTaskReport(Serial);
      else if (serialLine == "log") log_task::printStats(Serial);
      else if (serialLine == "selftest") {
        uint32_t info;
        bool network;
        uint32_t fail = selfTest(info, network);
        reportSelfTest(fail, info, network);
      }
      else if (serialLine == "factoryreset") factoryReset(4);
#if YM_PROTOTYPE
      else if (serialLine == "crash") {  // prototype: panic so that the next start reads the core dump (D114 check)
        Serial.println("[crash] abort() now: the next start must report the core dump");
        Serial.flush();
        abort();
      }
      else if (serialLine == "wdttest") {  // prototype: hold loopTask 15 s so the task watchdog fires (D97 check)
        Serial.println("[wdttest] loopTask busy for 15 s: the task watchdog should restart the central");
        uint32_t t = millis();
        while (millis() - t < 15000) {
        }
      }
#endif
      else if (serialLine == "flash") {
        Serial.printf("[flash] uptime %lu s\n", (unsigned long)(millis() / 1000));
        storage::printFlashStats(Serial);
        log_task::printFlashStats(Serial);
      }
      else if (time_svc::handleCommand(serialLine, Serial)) {}
      else if (wifi_mgr::handleCommand(serialLine, Serial)) {}
      else if (sensors::handleCommand(serialLine, Serial)) {}
      else if (cloud::handleCommand(serialLine, Serial)) {}
      else if (ota::handleCommand(serialLine, Serial)) {}
      else if (serialLine.length()) Serial.printf("Unknown command: %s\n", serialLine.c_str());
      serialLine = "";
    } else if (serialLine.length() < 128) {
      serialLine += c;
    }
  }
}

}  // namespace

void begin() {
  rtos::registerCurrentTask("loopTask");
  rtos::watchdogSubscribe();
  startedMs = millis();
  // Restarted by a watchdog: one work-class event per run with the reason and the task (D97).
  esp_reset_reason_t rr = esp_reset_reason();
  bool soft = false;
  int task = rtos::takeWatchdogNote(&soft);
  if (rr == ESP_RST_TASK_WDT || rr == ESP_RST_INT_WDT || rr == ESP_RST_WDT) {
    if (rr != ESP_RST_TASK_WDT || soft) task = 0;
    log_task::post(ylog::LogEventInput::make(ylog::EV_WATCHDOG_RESET, ylog::SEV_WARN, (uint32_t)task).value((int32_t)rr));
    Serial.printf("[health] restarted by the watchdog (reset reason %d), task %s\n", (int)rr, rtos::taskName(task));
  } else if (rr == ESP_RST_SW && soft) {  // the supervisor restarted because a task made no progress (D114)
    log_task::post(ylog::LogEventInput::make(ylog::EV_WATCHDOG_RESET, ylog::SEV_WARN, (uint32_t)task).value(ylog::WDT_SOFT_SYNC));
    Serial.printf("[health] restarted by the supervisor: task %s made no progress\n", rtos::taskName(task));
  }
  readCrashDump();
}

String lastCrash() { return crashSet.load(std::memory_order_acquire) ? String(crashBuf) : String(); }

uint32_t loopGapMaxMs(bool reset) {
  uint32_t v = loopGapMax.load();
  if (reset) loopGapMax = 0;
  return v;
}

void tick() {
  rtos::watchdogFeed();
  uint32_t now = millis();
  if (lastTickMs && now - lastTickMs > loopGapMax.load()) loopGapMax = now - lastTickMs;
  lastTickMs = now;
  if (!firstReportDone && now - startedMs >= cfg::kTaskReportFirstMs) {
    firstReportDone = true;
    lastReportMs = now;
    rtos::printTaskReport(Serial);
  } else if (YM_PROTOTYPE && firstReportDone && now - lastReportMs >= cfg::kTaskReportEveryMs) {  // D86
    lastReportMs = now;
    rtos::printTaskReport(Serial);
  }
  time_svc::tick();
  pollSerial();
  // t_sync is not on the task watchdog: restart when it made no progress for cfg::kSyncStallMs (D114).
  if (!syncRestartAsked &&
      yhealth::syncStalled((uint64_t)esp_timer_get_time() / 1000, cloud::lastAliveMs(), ota::pageUploadActive(),
                           cfg::kSyncStallMs)) {
    syncRestartAsked = true;
    int n = rtos::taskNumber("t_sync");
    Serial.printf("[health] t_sync made no progress for %lu s: restarting\n", (unsigned long)(cfg::kSyncStallMs / 1000));
    rtos::noteSoftWatchdog(n);
    requestRestart("t_sync made no progress");
  }
  if (now - startedMs >= cfg::kSelfTestAtMs && now - lastSelfTestMs >= 1000) {
    lastSelfTestMs = now;
    uint32_t info;
    bool network;
    uint32_t fail = selfTest(info, network);
    if (!selfTestReported) {
      selfTestReported = true;
      reportSelfTest(fail, info, network);
    }
    ota::onSelfTest(fail, network, millis(), optionalMissing(info).c_str());
  }
  if (const char* why = restartReason.load()) {
    Serial.printf("Restarting: %s\n", why);
    ota::noteRestart(why);
    sensors::saveDayForRestart();
    log_task::flushNow(3000);
    Serial.flush();
    delay(200);
    ESP.restart();
  }
}

void requestRestart(const char* reason) { restartReason = reason; }

void factoryReset(int32_t source) {
  log_task::post(ylog::LogEventInput::make(ylog::EV_FACTORY_RESET, ylog::SEV_WARN).value(source));
  bool ok = storage::settings().factoryReset();
  if (storage::eraseUnusableSecrets()) {}  // the owner asked: unusable secrets are erased (D114), the rest stays
  else ok &= storage::creds().factoryReset();
  ok &= cloud::eraseBinding();  // local link state only; the server key and the log cursor stay (D72)
  Serial.printf("[reset] factory reset %s: Wi-Fi networks, AP password, local link state erased; log kept\n",
                ok ? "done" : "INCOMPLETE");
  requestRestart("factory reset");
}

}  // namespace health
