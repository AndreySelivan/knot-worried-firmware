#include "event_log.h"

#include <string.h>

namespace ylog {
namespace {

const char* kNs = "ym-log";

Stamp stampOf(const LogConfig& c) { return c.clock ? c.clock() : Stamp{}; }

}  // namespace

uint32_t maxSegmentsFor(size_t capacityBytes, uint8_t pct) {
  uint64_t n = (uint64_t)capacityBytes * pct / 100 / kSegmentBytes;
  return n < kMinSegments ? kMinSegments : (uint32_t)n;
}

// ---------- startup ----------

void EventLog::loadKeys() {
  if (!kv_.getU32(kNs, "epoch", epoch_)) {
    epoch_ = newEpoch();
    kv_.setU32(kNs, "sent_seq", 0);
    kv_.setU32(kNs, "epoch", epoch_);
  }
  if (!kv_.getU32(kNs, "sent_seq", sentSeq_)) sentSeq_ = 0;
  if (!kv_.getU32(kNs, "seq_resv", seqResv_)) seqResv_ = 0;
  uint8_t pct;
  pct_ = (kv_.getU8(kNs, "log_pct", pct) && pct >= kLogPctMin && pct <= kLogPctMax) ? pct : kLogPctDefault;
}

uint32_t EventLog::newEpoch() {
  uint32_t e = 0;
  for (int i = 0; i < 8 && (e == 0 || e == epoch_); ++i) e = cfg_.random32 ? cfg_.random32() : 0;
  if (e == 0 || e == epoch_) e = epoch_ + 1;  // never 0, never the old one
  return e;
}

bool EventLog::begin(const LogConfig& cfg) {
  cfg_ = cfg;
  counters_ = {};
  segs_.clear();
  pending_.clear();
  loadKeys();

  std::vector<uint32_t> idx;
  if (!st_.list(idx)) return false;
  for (uint32_t i : idx) {
    if (i >= nextIdx_) nextIdx_ = i + 1;
    uint8_t hb[kHeaderSize];
    size_t size = st_.size(i);
    SegmentHeader h;
    HeaderCheck hc = size >= kHeaderSize && st_.read(i, 0, hb, kHeaderSize) == kHeaderSize
                         ? unpackHeader(hb, h) : HeaderCheck::Invalid;
    if (hc == HeaderCheck::Invalid) {  // torn creation or garbage
      st_.remove(i);
      counters_.removedTorn++;
      continue;
    }
    if (hc == HeaderCheck::NewerVersion) {  // written by newer firmware: keep, do not read
      segs_.push_back({i, h.firstSeq, 0, 0, true, true, true});
      counters_.foreignSegments++;
      continue;
    }
    if (h.epoch != epoch_) {  // left over from an interrupted clear()
      st_.remove(i);
      counters_.removedStale++;
      continue;
    }
    uint32_t body = (uint32_t)(size - kHeaderSize);
    uint32_t n = body / kRecordSize;
    if (n > kRecordsPerSegment) n = kRecordsPerSegment;
    bool torn = (body % kRecordSize) != 0;
    segs_.push_back({i, h.firstSeq, n, n, true, torn, false});
  }

  // A damaged last record means the tail cannot be trusted: never append after it.
  if (!segs_.empty() && !segs_.back().foreign && segs_.back().written > 0) {
    LogRecord r;
    if (!readRecord(segs_.back(), segs_.back().written - 1, r)) segs_.back().closed = true;
  }

  uint32_t last = scanLastValidSeq();
  maxStored_ = last;
  unsentValid_ = false;
  seq_ = last + 1;
  if (seqResv_ > seq_) seq_ = seqResv_;  // numbers below seqResv_ may have been handed out
  if (seq_ == 0) seq_ = 1;
  seqResv_ = seq_;  // forces a fresh reservation before the first append
  reserveIfNeeded();

  maxSegs_ = maxSegmentsFor(st_.capacityBytes(), pct_);
  trimToMax();
  return true;
}

uint32_t EventLog::scanLastValidSeq() {
  for (size_t k = segs_.size(); k-- > 0;) {
    const Seg& s = segs_[k];
    if (s.foreign) continue;
    for (uint32_t i = s.written; i-- > 0;) {
      LogRecord r;
      if (readRecord(s, i, r)) return r.seq;
    }
  }
  return 0;
}

bool EventLog::readRecord(const Seg& s, uint32_t i, LogRecord& r) {
  uint8_t b[kRecordSize];
  if (st_.read(s.idx, kHeaderSize + (size_t)i * kRecordSize, b, kRecordSize) != kRecordSize) return false;
  return unpackRecord(b, r) == Unpack::Ok;
}

// ---------- writing ----------

void EventLog::reserveIfNeeded() {
  if (seq_ < seqResv_) return;
  uint32_t next = seq_ + kSeqReserveBlock;
  if (!kv_.setU32(kNs, "seq_resv", next)) counters_.reserveErrors++;
  seqResv_ = next;
}

void EventLog::startSegment() {
  Seg s = {nextIdx_++, seq_, 0, 0, false, false, false};
  segs_.push_back(s);
}

uint32_t EventLog::unsentIn(const Seg& s) {
  if (s.foreign || !s.created) return 0;
  // Readable seqs grow within a segment (records are only appended, with higher seqs): from the end back to the first
  // readable record at or below the cursor, so only the unsent part is read.
  constexpr uint32_t kChunk = 32;
  uint8_t buf[kChunk * kRecordSize];
  uint32_t n = 0;
  for (uint32_t end = s.written; end > 0;) {
    uint32_t want = end < kChunk ? end : kChunk;
    uint32_t i = end - want;
    size_t got = st_.read(s.idx, kHeaderSize + (size_t)i * kRecordSize, buf, want * kRecordSize) / kRecordSize;
    for (size_t j = got; j-- > 0;) {
      LogRecord r;
      if (unpackRecord(buf + j * kRecordSize, r) != Unpack::Ok) continue;
      if (r.seq <= sentSeq_) return n;
      ++n;
    }
    end = i;
  }
  return n;
}

#ifdef YM_HOST_TEST
// The count of firmware up to 3.6.1, unchanged: every readable record of the segment at the cursor is read.
uint32_t EventLog::unsentRecountOld() {
  uint32_t unsent = 0;
  for (const auto& p : pending_) unsent += getU32(p.bytes + 4) > sentSeq_ ? 1 : 0;
  for (size_t k = segs_.size(); k-- > 0;) {
    const Seg& g = segs_[k];
    if (g.foreign) continue;
    if (g.firstSeq > sentSeq_) { unsent += g.written; continue; }
    if (!g.created) break;
    constexpr uint32_t kChunk = 32;
    uint8_t buf[kChunk * kRecordSize];
    for (uint32_t i = 0; i < g.written; i += kChunk) {
      uint32_t want = g.written - i < kChunk ? g.written - i : kChunk;
      size_t got = st_.read(g.idx, kHeaderSize + (size_t)i * kRecordSize, buf, want * kRecordSize);
      for (uint32_t j = 0; j < got / kRecordSize; ++j) {
        LogRecord r;
        if (unpackRecord(buf + j * kRecordSize, r) == Unpack::Ok && r.seq > sentSeq_) ++unsent;
      }
    }
    break;
  }
  return unsent;
}
#endif

uint32_t EventLog::evictOldest() {
  unsentValid_ = false;
  Seg s = segs_.front();
  uint32_t lost = unsentIn(s);
  if (s.created) st_.remove(s.idx);
  segs_.erase(segs_.begin());
  return lost;
}

void EventLog::trimToMax() {
  uint32_t lost = 0;
  while (segs_.size() > maxSegs_) lost += evictOldest();
  if (lost) {
    counters_.overwrittenUnsent += lost;
    append(LogEventInput::make(EV_LOG_OVERWRITTEN_UNSENT, SEV_WARN).count(lost), stampOf(cfg_));
  }
}

void EventLog::pushRecord(const LogEventInput& ev, const Stamp& when) {
  reserveIfNeeded();
  LogRecord r;
  r.type = ev.type;
  r.seq = seq_++;
  r.utc = when.utc;
  r.uptimeS = when.uptimeS;
  r.bootId = cfg_.bootId;
  r.flags = (uint8_t)((ev.flags & ~LF_TRUST_MASK) | ((when.trust << LF_TRUST_SHIFT) & LF_TRUST_MASK));
  r.severity = ev.severity;
  r.source = ev.source;
  memcpy(r.data, ev.data, 6);
  Pending p;
  p.idx = segs_.back().idx;
  packRecord(r, p.bytes);
  pending_.push_back(p);
  segs_.back().count++;
  if (unsentValid_) ++unsentCache_;  // r.seq > sentSeq_ always: markSent never goes past a seq not handed out
}

uint32_t EventLog::append(const LogEventInput& ev, const Stamp& when) {
  bool roll = segs_.empty() || segs_.back().closed || segs_.back().count >= kRecordsPerSegment;
  if (roll) {
    // Make room first so the new segment fits under the limit.
    uint32_t lost = 0;
    while (!segs_.empty() && segs_.size() + 1 > maxSegs_) lost += evictOldest();
    startSegment();
    if (lost) {
      counters_.overwrittenUnsent += lost;
      pushRecord(LogEventInput::make(EV_LOG_OVERWRITTEN_UNSENT, SEV_WARN).count(lost), stampOf(cfg_));
    }
  }
  uint32_t seq = seq_;
  pushRecord(ev, when);
  return seq;
}

bool EventLog::flush() {
  size_t i = 0;
  bool ok = true;
  std::vector<uint8_t> buf;
  while (i < pending_.size()) {
    uint32_t idx = pending_[i].idx;
    size_t j = i;
    buf.clear();
    while (j < pending_.size() && pending_[j].idx == idx) {
      buf.insert(buf.end(), pending_[j].bytes, pending_[j].bytes + kRecordSize);
      ++j;
    }
    Seg* s = nullptr;
    for (auto& x : segs_)
      if (x.idx == idx) s = &x;
    bool wrote = false;
    if (s) {
      if (!s->created) {
        SegmentHeader h;
        h.epoch = epoch_;
        h.firstSeq = getU32(buf.data() + 4);
        h.deviceId = cfg_.deviceId;
        h.index = idx;
        std::vector<uint8_t> all(kHeaderSize);
        packHeader(h, all.data());
        all.insert(all.end(), buf.begin(), buf.end());
        wrote = st_.create(idx, all.data(), all.size());
        s->created = wrote;
      } else {
        wrote = st_.append(idx, buf.data(), buf.size());
      }
      if (wrote) {
        s->written += (uint32_t)(j - i);
        uint32_t lastSeq = getU32(buf.data() + buf.size() - kRecordSize + 4);
        if (lastSeq > maxStored_) maxStored_ = lastSeq;
      } else {
        unsentValid_ = false;
        // Unknown state on storage: lose this batch, never append to this segment again.
        // A partly created file still counts, so the ring can remove it.
        s->closed = true;
        s->count = s->written;
        if (!s->created && st_.size(idx) > 0) s->created = true;
        counters_.writeErrors++;
        ok = false;
      }
    }
    if (!s) unsentValid_ = false;
    i = j;
  }
  pending_.clear();
  // Drop segments that never reached storage.
  for (size_t k = 0; k < segs_.size();) {
    if (!segs_[k].created && segs_[k].count == 0 && segs_[k].closed) segs_.erase(segs_.begin() + (long)k);
    else ++k;
  }
  return ok;
}

// ---------- cursor, clear, size ----------

bool EventLog::markSent(uint32_t seq) {
  if (seq <= sentSeq_) return true;
  if (seq >= seq_) return false;  // not handed out yet
  if (!kv_.setU32(kNs, "sent_seq", seq)) return false;
  sentSeq_ = seq;
  unsentValid_ = false;  // recounted only if a backlog is left (sentSeq_ < maxStored_)
  return true;
}

bool EventLog::clear() {
  uint32_t e = newEpoch();
  // sent_seq first: a crash before the epoch write only causes a resend (server dedups).
  bool ok = kv_.setU32(kNs, "sent_seq", 0);
  ok &= kv_.setU32(kNs, "epoch", e);
  if (!ok) return false;
  epoch_ = e;
  sentSeq_ = 0;
  for (auto& s : segs_)
    if (s.created) st_.remove(s.idx);
  segs_.clear();
  pending_.clear();
  maxStored_ = 0;
  unsentValid_ = false;
  append(LogEventInput::make(EV_LOG_CLEARED).count(e), stampOf(cfg_));
  return flush();
}

bool EventLog::setLogPct(uint8_t pct) {
  if (pct < kLogPctMin || pct > kLogPctMax) return false;
  if (!kv_.setU8(kNs, "log_pct", pct)) return false;
  pct_ = pct;
  maxSegs_ = maxSegmentsFor(st_.capacityBytes(), pct_);
  trimToMax();
  return true;
}

// ---------- reading ----------

void EventLog::forEach(uint32_t fromSeq, RecordFn cb, void* ctx) {
  constexpr uint32_t kChunk = 32;
  uint8_t buf[kChunk * kRecordSize];
  for (size_t k = 0; k < segs_.size(); ++k) {
    const Seg& s = segs_[k];
    if (s.foreign || !s.created) continue;
    if (k + 1 < segs_.size() && !segs_[k + 1].foreign && segs_[k + 1].firstSeq <= fromSeq) continue;
    for (uint32_t i = 0; i < s.written; i += kChunk) {
      uint32_t n = s.written - i < kChunk ? s.written - i : kChunk;
      size_t got = st_.read(s.idx, kHeaderSize + (size_t)i * kRecordSize, buf, n * kRecordSize);
      for (uint32_t j = 0; j < got / kRecordSize; ++j) {
        LogRecord r;
        if (unpackRecord(buf + j * kRecordSize, r) == Unpack::Ok && r.seq >= fromSeq && !cb(r, ctx)) return;
      }
    }
  }
  for (const auto& p : pending_) {
    LogRecord r;
    if (unpackRecord(p.bytes, r) == Unpack::Ok && r.seq >= fromSeq && !cb(r, ctx)) return;
  }
}

void EventLog::forEachBack(uint32_t beforeSeq, RecordFn cb, void* ctx) {
  for (size_t p = pending_.size(); p-- > 0;) {
    LogRecord r;
    if (unpackRecord(pending_[p].bytes, r) == Unpack::Ok && r.seq < beforeSeq && !cb(r, ctx)) return;
  }
  constexpr uint32_t kChunk = 32;
  uint8_t buf[kChunk * kRecordSize];
  for (size_t k = segs_.size(); k-- > 0;) {
    const Seg& s = segs_[k];
    if (s.foreign || !s.created || s.firstSeq >= beforeSeq) continue;
    // Seqs grow within a segment (with gaps after a restart): binary search for the first seq >= beforeSeq.
    // An unreadable record counts as below it; the seq check in the loop drops anything too new.
    uint32_t lo = 0, end = s.written;
    if (beforeSeq - s.firstSeq < end) end = beforeSeq - s.firstSeq;
    while (lo < end) {
      uint32_t mid = lo + (end - lo) / 2;
      LogRecord r;
      if (!readRecord(s, mid, r) || r.seq < beforeSeq) lo = mid + 1;
      else end = mid;
    }
    while (end > 0) {
      uint32_t n = end < kChunk ? end : kChunk;
      uint32_t i = end - n;
      size_t got = st_.read(s.idx, kHeaderSize + (size_t)i * kRecordSize, buf, n * kRecordSize) / kRecordSize;
      for (size_t j = got; j-- > 0;) {
        LogRecord r;
        if (unpackRecord(buf + j * kRecordSize, r) == Unpack::Ok && r.seq < beforeSeq && !cb(r, ctx)) return;
      }
      end = i;
    }
  }
}

#ifdef YM_HOST_TEST  // only host tests read records back this way
void EventLog::readLast(size_t n, std::vector<LogRecord>& out) {
  out.clear();
  if (!n) return;
  for (size_t p = pending_.size(); p-- > 0 && out.size() < n;) {
    LogRecord r;
    if (unpackRecord(pending_[p].bytes, r) == Unpack::Ok) out.push_back(r);
  }
  for (size_t k = segs_.size(); k-- > 0 && out.size() < n;) {
    const Seg& s = segs_[k];
    if (s.foreign || !s.created) continue;
    for (uint32_t i = s.written; i-- > 0 && out.size() < n;) {
      LogRecord r;
      if (readRecord(s, i, r)) out.push_back(r);
    }
  }
  for (size_t a = 0, b = out.size(); a + 1 < b; ++a, --b) std::swap(out[a], out[b - 1]);
}
#endif

LogStats EventLog::stats() {
  LogStats s = counters_;
  s.epoch = epoch_;
  s.segments = (uint32_t)segs_.size();
  s.maxSegments = maxSegs_;
  s.nextSeq = seq_;
  s.sentSeq = sentSeq_;
  s.pending = (uint32_t)pending_.size();
  s.logPct = pct_;
  s.unsent = unsent();
  return s;
}

uint32_t EventLog::recountUnsent() {
  uint32_t unsent = 0;
  for (const auto& p : pending_) unsent += getU32(p.bytes + 4) > sentSeq_ ? 1 : 0;
  for (size_t k = segs_.size(); k-- > 0;) {
    const Seg& g = segs_[k];
    if (g.foreign) continue;
    if (g.firstSeq > sentSeq_) { unsent += g.written; continue; }
    unsent += unsentIn(g);
    break;
  }
  return unsent;
}

uint32_t EventLog::unsent() {
  if (sentSeq_ >= maxStored_) {
    // Nothing readable on storage is above the cursor, so the segment at the cursor adds nothing: the count of
    // recountUnsent() without reading it (records of segments newer than the cursor are counted as written).
    uint32_t n = 0;
    for (const auto& p : pending_) n += getU32(p.bytes + 4) > sentSeq_ ? 1 : 0;
    for (size_t k = segs_.size(); k-- > 0;) {
      const Seg& g = segs_[k];
      if (g.foreign) continue;
      if (g.firstSeq <= sentSeq_) break;
      n += g.written;
    }
    return n;
  }
  if (!unsentValid_) {
    unsentCache_ = recountUnsent();
    unsentValid_ = true;
  }
  return unsentCache_;
}

}  // namespace ylog
