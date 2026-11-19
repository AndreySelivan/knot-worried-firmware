#pragma once
// Storage of log segments. Device: one LittleFS file per segment
// (platform/littlefs_seg_store). Host tests: in-memory fake with power-cut injection.
#include <stddef.h>
#include <stdint.h>

#include <vector>

namespace ylog {

class SegmentStore {
 public:
  virtual ~SegmentStore() = default;
  virtual bool list(std::vector<uint32_t>& indices) = 0;  // ascending
  virtual bool create(uint32_t index, const uint8_t* data, size_t len) = 0;  // new file with data
  virtual bool append(uint32_t index, const uint8_t* data, size_t len) = 0;
  virtual size_t size(uint32_t index) = 0;
  virtual size_t read(uint32_t index, size_t offset, uint8_t* buf, size_t len) = 0;
  virtual bool remove(uint32_t index) = 0;
  virtual size_t capacityBytes() = 0;  // size of the whole file system partition
};

}  // namespace ylog
