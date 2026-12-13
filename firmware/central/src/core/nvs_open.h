#pragma once
// Opening an NVS partition at start (D72, D114, 3.6.3). Portable (host tests): the platform gives the two ESP-IDF calls.
//
// The Arduino core opens "nvs" in initArduino(), before setup(), and when that fails with NO_FREE_PAGES or
// NEW_VERSION_FOUND it erases esp_partition_find_first(DATA, NVS): the FIRST NVS partition of the table, which is
// nvs_sec (0x9000, device key and Wi-Fi passwords), not "nvs" (core 3.3.12, cores/esp32/esp32-hal-misc.c). So the
// firmware opens "nvs" itself earlier, from verifyRollbackLater() (called by initArduino() just before), and erases
// only "nvs" when it is unusable. The core's own nvs_flash_init() then finds "nvs" open and returns ESP_OK
// (nvs::NVSPartitionManager::init_partition returns early for an open partition, objdump), so it erases nothing.
// The result of that early open is kept and handed to the store's begin() (STORAGE_FAULT, Serial).
#include <stdint.h>

namespace ykv {

constexpr int32_t kNvsErrNoFreePages = 0x110d;   // ESP_ERR_NVS_NO_FREE_PAGES
constexpr int32_t kNvsErrNewVersion = 0x1110;    // ESP_ERR_NVS_NEW_VERSION_FOUND

// A layout that cannot be used as it is (the two codes on which ESP-IDF says to erase the partition).
inline bool nvsUnusableLayout(int32_t e) { return e == kNvsErrNoFreePages || e == kNvsErrNewVersion; }

class NvsOps {
 public:
  virtual ~NvsOps() = default;
  virtual int32_t init(const char* label) = 0;   // nvs_flash_init_partition: 0 = ESP_OK
  virtual int32_t erase(const char* label) = 0;  // nvs_flash_erase_partition: 0 = ESP_OK
};

struct OpenResult {
  int32_t initError = 0;  // esp_err of the first init, 0 = it opened as it was
  bool ok = false;        // usable now
  bool erased = false;    // erased and started empty (eraseIfUnusable)
  bool unusable = false;  // kept as it was and not usable (not eraseIfUnusable)
};

// eraseIfUnusable: main settings ("nvs"); false: secrets (nvs_sec), never erased by the firmware alone.
OpenResult openNvs(NvsOps& ops, const char* label, bool eraseIfUnusable);

// Keeps the result of the early open of one partition until its store's begin() takes it.
class EarlyNvs {
 public:
  void open(NvsOps& ops, const char* label, bool eraseIfUnusable);
  // The early result for label (once), else a normal open.
  OpenResult take(NvsOps& ops, const char* label, bool eraseIfUnusable);
  bool pending() const { return label_ != nullptr; }

 private:
  const char* label_ = nullptr;
  OpenResult r_;
};

}  // namespace ykv
