#include "storage.h"

#include <Arduino.h>


#include "../platform/nvs_kv_store.h"
#include "log_task.h"

using ysettings::SchemaState;

namespace storage {
namespace {

constexpr const char* kMainLabel = "nvs";  // the partition the Arduino core opens in initArduino()
NvsKvStore nvsMain(kMainLabel, true);
NvsKvStore nvsSec("nvs_sec", false);  // never erased without the owner (D114)
ysettings::Settings cfgStore(nvsMain);  // production: no migrations yet (schema 1)
ycred::CredStore credStore(nvsSec);

uint32_t boot = 0;
bool mainOk = false, secOk = false;

}  // namespace

void openEarly() { NvsKvStore::openEarly(kMainLabel); }

bool begin() {
  using namespace ylog;
  bool ok = nvsMain.begin();
  mainOk = ok;
  if (nvsMain.erased()) {
    Serial.printf("ERROR: nvs partition unusable (0x%lx): erased, settings start empty\n", (unsigned long)nvsMain.initError());
    log_task::post(LogEventInput::make(EV_STORAGE_FAULT, SEV_WARN, SRC_PART_NVS).storageFault(nvsMain.initError(), STORAGE_ERASED));
  }
  secOk = nvsSec.begin();
  if (!secOk) {
    Serial.printf("ERROR: nvs_sec partition init failed (0x%lx)%s\n", (unsigned long)nvsSec.initError(),
                  nvsSec.unusable() ? ": kept as it is (device key, Wi-Fi passwords); a factory reset erases it" : "");
    if (nvsSec.unusable())
      log_task::post(LogEventInput::make(EV_STORAGE_FAULT, SEV_WARN, SRC_PART_NVS_SEC).storageFault(nvsSec.initError(), STORAGE_KEPT));
    ok = false;
  }
  SchemaState st = cfgStore.begin();
  boot = cfgStore.incrementBootCount();
  Serial.printf("Settings schema %u (%s), boot #%lu\n", (unsigned)cfgStore.storedSchema(),
                st == SchemaState::Fresh ? "fresh" : st == SchemaState::Current ? "current"
                : st == SchemaState::Migrated ? "migrated" : st == SchemaState::Newer ? "NEWER, read-only"
                : "MIGRATION FAILED, read-only", (unsigned long)boot);
  if (st == SchemaState::Newer)
    log_task::post(LogEventInput::make(EV_SETTINGS_SCHEMA_NEWER, SEV_WARN).value(cfgStore.storedSchema()));
  else if (st == SchemaState::Migrated)
    log_task::post(LogEventInput::make(EV_SETTINGS_MIGRATED).value(cfgStore.storedSchema()));
  else if (st == SchemaState::MigrationFailed)
    log_task::post(LogEventInput::make(EV_SETTINGS_MIGRATED, SEV_WARN).value(-(int32_t)cfgStore.storedSchema()));

  ycred::State cs = credStore.begin();
  if (cs == ycred::State::Newer) Serial.println("WARNING: secrets written by newer firmware; read-only");
  secOk = secOk && credStore.writable();
  return ok;
}

ysettings::Settings& settings() { return cfgStore; }
ykv::KvStore& mainKv() { return nvsMain; }
ycred::CredStore& creds() { return credStore; }
uint32_t bootId() { return boot; }
bool nvsOk() { return mainOk && cfgStore.writable(); }
bool secretsOk() { return secOk; }

bool eraseUnusableSecrets() {
  if (!nvsSec.unusable()) return false;
  int32_t err = nvsSec.initError();
  bool ok = nvsSec.eraseUnusable();
  Serial.printf("[reset] nvs_sec was unusable: %s\n", ok ? "erased; a new device key is made at the next start" : "erase FAILED");
  if (ok)
    log_task::post(ylog::LogEventInput::make(ylog::EV_STORAGE_FAULT, ylog::SEV_WARN, ylog::SRC_PART_NVS_SEC)
                       .storageFault(err, ylog::STORAGE_ERASED_BY_RESET));
  return ok;
}

void printFlashStats(Print& out) {
  out.printf("[flash] NVS nvs: %lu writes, %lu skipped (same value) | nvs_sec: %lu writes, %lu skipped\n",
             (unsigned long)nvsMain.writes(), (unsigned long)nvsMain.skipped(), (unsigned long)nvsSec.writes(),
             (unsigned long)nvsSec.skipped());
}

}  // namespace storage
