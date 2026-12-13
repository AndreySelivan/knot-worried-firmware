#pragma once
// KvStore over one NVS partition (ESP-IDF nvs API).
#include "../core/kv_store.h"

class NvsKvStore : public ykv::KvStore {
 public:
  // eraseIfUnusable: a partition that cannot be used as it is (no free page, newer NVS format) is erased and started
  // empty; false (secrets, D114): it stays as it is and unusable, nothing is erased.
  NvsKvStore(const char* partitionLabel, bool eraseIfUnusable) : label_(partitionLabel), eraseIfUnusable_(eraseIfUnusable) {}
  bool begin();  // nvs_flash_init_partition, or the result of openEarly() for this partition
  // Before initArduino() opens "nvs" (from verifyRollbackLater()): open the main settings partition and erase only it
  // when unusable, so that the core does not erase the first NVS partition, nvs_sec (core/nvs_open.h, D114, 3.6.3).
  static void openEarly(const char* partitionLabel);
  // What begin() met: 0 = the partition opened as it was; else the esp_err of the first init.
  int32_t initError() const { return initError_; }
  bool erased() const { return erased_; }    // begin() erased it (eraseIfUnusable)
  bool unusable() const { return unusable_; }  // kept as it was and not usable (not eraseIfUnusable)
  // The owner asked for it (factory reset): erase an unusable partition and start it empty. True if it is usable now.
  bool eraseUnusable();
  const char* label() const { return label_; }

  ykv::Result get(const char* ns, const char* key, ykv::Type t, void* buf, size_t* len) override;
  ykv::Result set(const char* ns, const char* key, ykv::Type t, const void* buf, size_t len) override;
  ykv::Result erase(const char* ns, const char* key) override;
  ykv::Result eraseNamespace(const char* ns) override;

  // Flash wear accounting: real writes, and writes skipped because the value was already stored.
  uint32_t writes() const { return writes_; }
  uint32_t skipped() const { return skipped_; }

 private:
  const char* label_;
  bool eraseIfUnusable_;
  int32_t initError_ = 0;
  bool erased_ = false, unusable_ = false;
  uint32_t writes_ = 0;
  uint32_t skipped_ = 0;
};
