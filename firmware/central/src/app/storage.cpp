#include "storage.h"

#include <Arduino.h>


#include "../platform/nvs_kv_store.h"
#include "log_task.h"

using ysettings::SchemaState;

namespace storage {
namespace {

NvsKvStore nvsMain("nvs");
NvsKvStore nvsSec("nvs_sec");
ysettings::Settings cfgStore(nvsMain);  // production: no migrations yet (schema 1)
ycred::CredStore credStore(nvsSec);

uint32_t boot = 0;
bool mainOk = false, secOk = false;

}  // namespace

bool begin() {
  bool ok = nvsMain.begin();
  mainOk = ok;
  secOk = nvsSec.begin();
  if (!secOk) {
    Serial.println("ERROR: nvs_sec partition init failed");
    ok = false;
  }
  SchemaState st = cfgStore.begin();
  boot = cfgStore.incrementBootCount();
  Serial.printf("Settings schema %u (%s), boot #%lu\n", (unsigned)cfgStore.storedSchema(),
                st == SchemaState::Fresh ? "fresh" : st == SchemaState::Current ? "current"
                : st == SchemaState::Migrated ? "migrated" : st == SchemaState::Newer ? "NEWER, read-only"
                : "MIGRATION FAILED, read-only", (unsigned long)boot);
  using namespace ylog;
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

void printFlashStats(Print& out) {
  out.printf("[flash] NVS nvs: %lu writes, %lu skipped (same value) | nvs_sec: %lu writes, %lu skipped\n",
             (unsigned long)nvsMain.writes(), (unsigned long)nvsMain.skipped(), (unsigned long)nvsSec.writes(),
             (unsigned long)nvsSec.skipped());
}

}  // namespace storage
