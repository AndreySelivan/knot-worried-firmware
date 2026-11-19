#pragma once
// Helpers for reading the log on the page (FIRMWARE_ARCHITECTURE.md section 8): first time anchor of
// every boot, time of a record (restored from its boot's anchor when it was written without time),
// bytes written in the last 24 hours. Portable.
#include <stddef.h>
#include <stdint.h>

#include <vector>

#include "log_format.h"

namespace ylog {

class AnchorIndex {
 public:
  static constexpr size_t kMaxBoots = 4096;
  void clear() { v_.clear(); }
  // Keeps the first anchor of each boot.
  void add(uint16_t bootId, uint32_t offset, uint8_t trust);
  bool find(uint16_t bootId, uint32_t& offset, uint8_t& trust) const;
  size_t size() const { return v_.size(); }

 private:
  struct Entry {
    uint16_t boot;
    uint8_t trust;
    uint32_t offset;
  };
  std::vector<Entry> v_;  // sorted by boot id
};

struct RecordTime {
  uint32_t utc;   // 0 = unknown
  bool restored;  // from the boot's anchor
  uint8_t trust;
};
RecordTime recordTime(const LogRecord& r, const AnchorIndex& a);

// Bytes written in the last 24 h from a running total, one snapshot per hour.
class ByteWindow {
 public:
  void update(uint64_t nowMs, uint32_t totalBytes);
  uint32_t last24h(uint32_t totalBytes) const;
  bool full() const { return n_ >= 25; }  // a whole day is covered (else: since boot)

 private:
  uint32_t snap_[25] = {};  // totals at the start of the last 25 hours, ring
  uint64_t hour_ = UINT64_MAX;
  uint32_t n_ = 0;
};

}  // namespace ylog
