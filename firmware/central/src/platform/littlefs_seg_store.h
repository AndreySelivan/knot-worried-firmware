#pragma once
// SegmentStore on LittleFS: one file per segment, <dir>/s_NNNNNN.bin (/log, /sum).
#include <FS.h>

#include "../core/seg_store.h"

class LittleFsSegStore : public ylog::SegmentStore {
 public:
  explicit LittleFsSegStore(const char* dir) : dir_(dir) {}
  // Mounts the "spiffs" partition at /littlefs; formats it if it cannot be mounted.
  // formatted is set when that happened (the log then starts a new epoch). Call once.
  static bool mount(bool& formatted);
  bool ensureDir();

  bool list(std::vector<uint32_t>& indices) override;
  bool create(uint32_t index, const uint8_t* data, size_t len) override;
  bool append(uint32_t index, const uint8_t* data, size_t len) override;
  size_t size(uint32_t index) override;
  size_t read(uint32_t index, size_t offset, uint8_t* buf, size_t len) override;
  bool remove(uint32_t index) override;
  size_t capacityBytes() override;

  // Flash wear accounting since boot.
  uint32_t creates() const { return creates_; }
  uint32_t appends() const { return appends_; }
  uint32_t bytesWritten() const { return bytes_; }
  uint32_t reads() const { return reads_; }
  uint32_t bytesRead() const { return readBytes_; }

 private:
  void pathOf(uint32_t i, char out[32]) const;
  void dropCache();
  const char* dir_;
  fs::File readFile_;  // one cached read handle: readers go through a segment in order
  uint32_t readIdx_ = UINT32_MAX;
  uint32_t creates_ = 0, appends_ = 0, bytes_ = 0, reads_ = 0, readBytes_ = 0;
};
