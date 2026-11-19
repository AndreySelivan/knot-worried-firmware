#pragma once
// KvStore over one NVS partition (ESP-IDF nvs API).
#include "../core/kv_store.h"

class NvsKvStore : public ykv::KvStore {
 public:
  explicit NvsKvStore(const char* partitionLabel) : label_(partitionLabel) {}
  bool begin();  // nvs_flash_init_partition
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
  uint32_t writes_ = 0;
  uint32_t skipped_ = 0;
};
