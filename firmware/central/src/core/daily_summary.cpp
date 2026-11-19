#include "daily_summary.h"

#include <string.h>

#include "log_format.h"
#include "log_types.h"

using ylog::getU16;
using ylog::getU32;
using ylog::putU16;
using ylog::putU32;

namespace ysum {

void DayRecord::pack(uint8_t o[kSize]) const {
  memset(o, 0, kSize);
  putU16(o, kMagic);
  o[2] = kVersion;
  o[3] = flags;
  putU32(o + 4, day);
  putU16(o + 8, pumpCount[0]);
  putU16(o + 10, pumpCount[1]);
  putU32(o + 12, pumpSec[0]);
  putU32(o + 16, pumpSec[1]);
  putU16(o + 20, vMinMv);
  putU16(o + 22, vMaxMv);
  o[24] = rhAvg;
  o[25] = rhMax;
  o[26] = (uint8_t)tMin;
  o[27] = (uint8_t)tMax;
  putU16(o + 28, waterCount);
  putU32(o + 30, waterSec);
  putU16(o + 38, ylog::crc16(o, 38));
}

bool DayRecord::unpack(const uint8_t* in, size_t len) {
  if (len < kSizeV1 || getU16(in) != kMagic) return false;
  if (in[2] == 1) {
    if (getU16(in + 30) != ylog::crc16(in, 30)) return false;
  } else if (in[2] == kVersion && len >= kSize) {
    if (getU16(in + 38) != ylog::crc16(in, 38)) return false;
  } else {
    return false;
  }
  flags = in[3];
  day = getU32(in + 4);
  pumpCount[0] = getU16(in + 8);
  pumpCount[1] = getU16(in + 10);
  pumpSec[0] = getU32(in + 12);
  pumpSec[1] = getU32(in + 16);
  vMinMv = getU16(in + 20);
  vMaxMv = getU16(in + 22);
  rhAvg = in[24];
  rhMax = in[25];
  tMin = (int8_t)in[26];
  tMax = (int8_t)in[27];
  waterCount = in[2] == 1 ? 0 : getU16(in + 28);
  waterSec = in[2] == 1 ? 0 : getU32(in + 30);
  return true;
}

// ---------- accumulator ----------

void DayAccumulator::reset(uint32_t day) {
  *this = DayAccumulator();
  day_ = day;
}

void DayAccumulator::addPumpRun(uint8_t ch, uint32_t seconds) {
  if (ch > 1) return;
  if (pumpCount_[ch] < 0xFFFF) ++pumpCount_[ch];
  pumpSec_[ch] += seconds;
}

void DayAccumulator::addWaterAppeared() {
  if (waterCount_ < 0xFFFF) ++waterCount_;
}

void DayAccumulator::addV1(int32_t mv) {
  if (mv < vMin_) vMin_ = mv;
  if (mv > vMax_) vMax_ = mv;
}

void DayAccumulator::addT1(int32_t mc) {
  if (mc < tMin_) tMin_ = mc;
  if (mc > tMax_) tMax_ = mc;
}

void DayAccumulator::addHumidity(int32_t rhMilli) {
  int32_t pct = (rhMilli + 500) / 1000;
  if (pct < 0 || pct > 100) return;
  rhSum_ += (uint32_t)pct;
  ++rhCount_;
  if (pct > rhMax_) rhMax_ = pct;
}

static uint16_t clampMv(int32_t mv) { return mv < 0 ? 0 : mv >= 0xFFFF ? 0xFFFE : (uint16_t)mv; }
static int8_t roundC(int32_t mc) {
  int32_t c = mc >= 0 ? (mc + 500) / 1000 : (mc - 500) / 1000;
  return (int8_t)(c < -127 ? -127 : c > 127 ? 127 : c);
}

DayRecord DayAccumulator::current() const {
  DayRecord r;
  r.flags = flags_;
  r.day = day_;
  for (int i = 0; i < 2; ++i) {
    r.pumpCount[i] = pumpCount_[i];
    r.pumpSec[i] = pumpSec_[i];
  }
  if (vMin_ <= vMax_) {
    r.vMinMv = clampMv(vMin_);
    r.vMaxMv = clampMv(vMax_);
  }
  if (rhCount_) {
    r.rhAvg = (uint8_t)((rhSum_ + rhCount_ / 2) / rhCount_);
    r.rhMax = (uint8_t)rhMax_;
  }
  if (tMin_ <= tMax_) {
    r.tMin = roundC(tMin_);
    r.tMax = roundC(tMax_);
  }
  r.waterCount = waterCount_;
  r.waterSec = waterSec_;
  return r;
}

bool DayAccumulator::roll(uint32_t utc, uint8_t trust, DayRecord& closed) {
  if (!utc) return false;
  uint32_t today = utc / 86400;
  if (day_ == 0) {
    day_ = today;
    return false;
  }
  if (today <= day_) return false;  // same day, or the clock went back: stay on this day
  closed = current();
  if (!trust) closed.flags |= DF_UNTRUSTED;
  reset(today);
  return true;
}

void DayAccumulator::save(uint8_t o[kStateSize], bool clean) const {
  memset(o, 0, kStateSize);
  o[0] = 2;  // state version
  o[1] = (uint8_t)(flags_ | (clean ? 0x80 : 0));
  putU32(o + 2, day_);
  putU16(o + 6, pumpCount_[0]);
  putU16(o + 8, pumpCount_[1]);
  putU32(o + 10, pumpSec_[0]);
  putU32(o + 14, pumpSec_[1]);
  putU32(o + 18, (uint32_t)vMin_);
  putU32(o + 22, (uint32_t)vMax_);
  putU32(o + 26, (uint32_t)tMin_);
  putU32(o + 30, (uint32_t)tMax_);
  putU32(o + 34, rhSum_);
  putU32(o + 38, rhCount_);
  putU32(o + 42, (uint32_t)rhMax_);
  putU16(o + 46, waterCount_);
  putU32(o + 48, waterSec_);
  putU16(o + 54, ylog::crc16(o, 54));
}

bool DayAccumulator::restore(const uint8_t* in, size_t len) {
  bool v1 = len == kStateSizeV1 && in[0] == 1 && getU16(in + 46) == ylog::crc16(in, 46);
  bool v2 = len == kStateSize && in[0] == 2 && getU16(in + 54) == ylog::crc16(in, 54);
  if (!v1 && !v2) return false;
  bool clean = in[1] & 0x80;
  flags_ = (uint8_t)((in[1] & 0x7F) | (clean ? 0 : DF_INCOMPLETE));
  day_ = getU32(in + 2);
  pumpCount_[0] = getU16(in + 6);
  pumpCount_[1] = getU16(in + 8);
  pumpSec_[0] = getU32(in + 10);
  pumpSec_[1] = getU32(in + 14);
  vMin_ = (int32_t)getU32(in + 18);
  vMax_ = (int32_t)getU32(in + 22);
  tMin_ = (int32_t)getU32(in + 26);
  tMax_ = (int32_t)getU32(in + 30);
  rhSum_ = getU32(in + 34);
  rhCount_ = getU32(in + 38);
  rhMax_ = (int32_t)getU32(in + 42);
  waterCount_ = v2 ? getU16(in + 46) : 0;
  waterSec_ = v2 ? getU32(in + 48) : 0;
  return true;
}

// ---------- long-term journal ----------

size_t SummaryLog::recSize(uint32_t file) {
  uint8_t h[3];
  if (st_.read(file, 0, h, 3) != 3) return DayRecord::kSize;
  return DayRecord::sizeOf(h[2]);
}

bool SummaryLog::begin() {
  files_.clear();
  count_ = 0;
  lastRecords_ = 0;
  lastClosed_ = true;
  if (!st_.list(files_)) return false;
  for (uint32_t f : files_) count_ += (uint32_t)(st_.size(f) / recSize(f));
  if (!files_.empty()) {
    size_t sz = st_.size(files_.back());
    size_t rs = recSize(files_.back());
    lastRecords_ = (uint32_t)(sz / rs);
    // Torn tail, or a file of the older record format: never append behind it.
    lastClosed_ = sz % rs != 0 || rs != DayRecord::kSize;
  }
  return true;
}

bool SummaryLog::append(const DayRecord& r) {
  uint8_t b[DayRecord::kSize];
  r.pack(b);
  if (files_.empty() || lastClosed_ || lastRecords_ >= kPerFile) {
    uint32_t idx = files_.empty() ? 0 : files_.back() + 1;
    if (!st_.create(idx, b, sizeof(b))) return false;
    files_.push_back(idx);
    lastRecords_ = 1;
    lastClosed_ = false;
    ++count_;
    while (files_.size() > kMaxFiles) {
      count_ -= (uint32_t)(st_.size(files_.front()) / recSize(files_.front()));
      st_.remove(files_.front());
      files_.erase(files_.begin());
    }
    return true;
  }
  if (!st_.append(files_.back(), b, sizeof(b))) {
    lastClosed_ = true;  // the tail may be torn now
    return false;
  }
  ++lastRecords_;
  ++count_;
  return true;
}

void SummaryLog::readAll(std::vector<DayRecord>& out) {
  out.clear();
  uint8_t b[DayRecord::kSize];
  for (uint32_t f : files_) {
    size_t rs = recSize(f);
    size_t n = st_.size(f) / rs;
    for (size_t i = 0; i < n; ++i) {
      DayRecord r;
      if (st_.read(f, i * rs, b, rs) == rs && r.unpack(b, rs)) out.push_back(r);
    }
  }
}

}  // namespace ysum
