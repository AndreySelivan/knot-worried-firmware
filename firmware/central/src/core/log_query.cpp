#include "log_query.h"

#include <algorithm>

namespace ylog {

void AnchorIndex::add(uint16_t bootId, uint32_t offset, uint8_t trust) {
  auto it = std::lower_bound(v_.begin(), v_.end(), bootId, [](const Entry& e, uint16_t b) { return e.boot < b; });
  if (it != v_.end() && it->boot == bootId) return;  // first anchor wins
  if (v_.size() >= kMaxBoots) {
    v_.erase(v_.begin());
    it = std::lower_bound(v_.begin(), v_.end(), bootId, [](const Entry& e, uint16_t b) { return e.boot < b; });
  }
  v_.insert(it, Entry{bootId, trust, offset});
}

bool AnchorIndex::find(uint16_t bootId, uint32_t& offset, uint8_t& trust) const {
  auto it = std::lower_bound(v_.begin(), v_.end(), bootId, [](const Entry& e, uint16_t b) { return e.boot < b; });
  if (it == v_.end() || it->boot != bootId) return false;
  offset = it->offset;
  trust = it->trust;
  return true;
}

RecordTime recordTime(const LogRecord& r, const AnchorIndex& a) {
  if (r.utc) return {r.utc, false, r.timeTrust()};
  uint32_t off;
  uint8_t trust;
  if (a.find(r.bootId, off, trust)) return {off + r.uptimeS, true, trust};
  return {0, false, 0};
}

void ByteWindow::update(uint64_t nowMs, uint32_t total) {
  uint64_t h = nowMs / 3600000ULL;
  if (h == hour_) return;
  hour_ = h;
  snap_[n_ % 25] = total;
  ++n_;
}

uint32_t ByteWindow::last24h(uint32_t total) const {
  if (n_ < 25) return total;  // less than a day of uptime: everything since boot
  return total - snap_[n_ % 25];  // the oldest of the 25 hourly snapshots: 24 h ago
}

}  // namespace ylog
