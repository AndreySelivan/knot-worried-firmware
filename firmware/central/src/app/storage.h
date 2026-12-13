#pragma once
// Owns the storage back-ends: main NVS ("nvs"), secrets NVS ("nvs_sec"), settings.
#include <Arduino.h>
#include <stdint.h>

#include "../core/cred_store.h"
#include "../core/kv_store.h"
#include "../core/settings.h"

namespace storage {

// Before setup(), from verifyRollbackLater(): opens "nvs" before the Arduino core does (D114, 3.6.3).
void openEarly();
bool begin();                    // in setup(), before any task starts
ysettings::Settings& settings();
ykv::KvStore& mainKv();
ycred::CredStore& creds();       // the only access to secrets (nvs_sec)
uint32_t bootId();               // ym-sys/boot_cnt of this run
bool nvsOk();                    // main NVS opened and settings writable (self-test)
bool secretsOk();                // nvs_sec opened and secrets writable
// Factory reset only (D114): nvs_sec that could not be used as it was (kept at start) is erased now. True if erased.
bool eraseUnusableSecrets();
void printFlashStats(Print& out); // NVS writes done / skipped since boot

}  // namespace storage
