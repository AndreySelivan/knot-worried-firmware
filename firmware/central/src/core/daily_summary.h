#pragma once
// Daily summary (FIRMWARE_ARCHITECTURE.md section 8, decision D55): accumulation of the current
// UTC day and the small long-term journal of 32-byte day records. Portable.
#include <stddef.h>
#include <stdint.h>

#include <vector>

#include "seg_store.h"

namespace ysum {

constexpr uint8_t DF_SIM = 0x01;         // simulated data during the day
constexpr uint8_t DF_INCOMPLETE = 0x02;  // part of the day lost (power cut)
constexpr uint8_t DF_UNTRUSTED = 0x04;   // time not confirmed (trust 0) when the day was closed

constexpr uint16_t kNoMv = 0xFFFF;
constexpr uint8_t kNoRh = 0xFF;
constexpr int8_t kNoTemp = -128;

struct DayRecord {
  static constexpr size_t kSize = 40;    // version 2 (water added)
  static constexpr size_t kSizeV1 = 32;
  static constexpr uint16_t kMagic = 0x4459;  // "YD"
  static constexpr uint8_t kVersion = 2;
  static size_t sizeOf(uint8_t version) { return version == 1 ? kSizeV1 : kSize; }
  uint8_t flags = 0;
  uint32_t day = 0;  // utc / 86400
  uint16_t pumpCount[2] = {0, 0};
  uint32_t pumpSec[2] = {0, 0};
  uint16_t vMinMv = kNoMv, vMaxMv = kNoMv;
  uint8_t rhAvg = kNoRh, rhMax = kNoRh;
  int8_t tMin = kNoTemp, tMax = kNoTemp;
  uint16_t waterCount = 0;  // times water appeared
  uint32_t waterSec = 0;    // seconds with water

  void pack(uint8_t out[kSize]) const;
  bool unpack(const uint8_t* in, size_t len);  // v1 (32 bytes) or v2; false: bad magic, version, size or CRC
};

// Accumulates the current day. Times are UTC seconds (0 = unknown).
class DayAccumulator {
 public:
  static constexpr size_t kStateSize = 56;
  static constexpr size_t kStateSizeV1 = 48;

  void addPumpRun(uint8_t ch, uint32_t seconds);
  void addV1(int32_t mv);
  void addT1(int32_t milliC);
  void addHumidity(int32_t rhMilli);
  void addWaterAppeared();
  void addWaterSeconds(uint32_t s) { waterSec_ += s; }
  void markSim() { flags_ |= DF_SIM; }

  // Call regularly with the current time. When the UTC day changed, the finished day is written
  // to `closed`, accumulation restarts and true is returned. A day without a date (time unknown
  // so far) takes the date of the first known time.
  bool roll(uint32_t utc, uint8_t trust, DayRecord& closed);
  DayRecord current() const;  // the day so far (for the page)
  uint32_t day() const { return day_; }

  // Persistence of the day so far (ym-sum/today). clean = written right before a planned restart.
  void save(uint8_t out[kStateSize], bool clean) const;
  bool restore(const uint8_t* in, size_t len);  // marks the day incomplete unless saved clean

 private:
  void reset(uint32_t day);
  uint32_t day_ = 0;
  uint8_t flags_ = 0;
  uint16_t pumpCount_[2] = {0, 0};
  uint32_t pumpSec_[2] = {0, 0};
  int32_t vMin_ = INT32_MAX, vMax_ = INT32_MIN;
  int32_t tMin_ = INT32_MAX, tMax_ = INT32_MIN;
  uint32_t rhSum_ = 0, rhCount_ = 0;  // whole percent
  int32_t rhMax_ = -1;
  uint16_t waterCount_ = 0;
  uint32_t waterSec_ = 0;
};

// Long-term journal: files of 366 records, at most 30 files (about 30 years).
class SummaryLog {
 public:
  static constexpr uint32_t kPerFile = 366;
  static constexpr uint32_t kMaxFiles = 30;
  explicit SummaryLog(ylog::SegmentStore& st) : st_(st) {}
  bool begin();
  bool append(const DayRecord& r);
  // All valid records, oldest first.
  void readAll(std::vector<DayRecord>& out);
  uint32_t count() const { return count_; }

 private:
  ylog::SegmentStore& st_;
  size_t recSize(uint32_t file);  // from the version byte of the file's first record
  std::vector<uint32_t> files_;
  uint32_t lastRecords_ = 0;  // records in the newest file
  bool lastClosed_ = true;    // newest file has a torn tail: start a new one
  uint32_t count_ = 0;
};

}  // namespace ysum
