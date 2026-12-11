#pragma once
// Event log on a SegmentStore (FIRMWARE_ARCHITECTURE.md section 7).
// Single writer: not thread-safe, the caller (t_log) serialises access.
// Portable: depends on SegmentStore and KvStore only.
#include <stddef.h>
#include <stdint.h>

#include <vector>

#include "kv_store.h"
#include "log_format.h"
#include "log_types.h"
#include "seg_store.h"

namespace ylog {

constexpr uint32_t kSeqReserveBlock = 1024;
constexpr uint8_t kLogPctMin = 20, kLogPctMax = 80, kLogPctDefault = 60;
constexpr uint32_t kMinSegments = 2;

// Time stamp for a record: UTC (0 = unknown), trust level 0..2, uptime in seconds.
struct Stamp {
  uint32_t utc = 0;
  uint8_t trust = 0;
  uint32_t uptimeS = 0;
};

struct LogConfig {
  uint32_t deviceId = 0;
  uint16_t bootId = 0;
  uint32_t (*random32)() = nullptr;  // epoch generation
  Stamp (*clock)() = nullptr;        // for records the log writes itself
};

struct LogStats {
  uint32_t epoch, segments, maxSegments, nextSeq, sentSeq, unsent, pending;
  uint8_t logPct;
  uint32_t removedTorn, removedStale, foreignSegments;  // found at begin()
  uint32_t overwrittenUnsent;                            // since begin()
  uint32_t writeErrors, reserveErrors;                   // since begin()
};

uint32_t maxSegmentsFor(size_t capacityBytes, uint8_t pct);

class EventLog {
 public:
  EventLog(SegmentStore& store, ykv::KvStore& kv) : st_(store), kv_(kv) {}

  // Recovers state after any shutdown, including power loss mid-write.
  bool begin(const LogConfig& cfg);

  // Assigns the next seq and buffers the record; flush() writes it. Returns the seq.
  uint32_t append(const LogEventInput& ev, const Stamp& when);
  bool flush();
  size_t pending() const { return pending_.size(); }

  // Server confirmed everything up to seq (only moves forward, persisted).
  bool markSent(uint32_t seq);
  // New epoch, all segments removed, sent cursor reset; first record LOG_CLEARED.
  bool clear();
  // 20..80 % of the partition; trims the oldest segments if needed.
  bool setLogPct(uint8_t pct);

  // Calls cb for every readable record with seq >= fromSeq, oldest first (pending included).
  // cb returns false to stop.
  using RecordFn = bool (*)(const LogRecord&, void* ctx);
  void forEach(uint32_t fromSeq, RecordFn cb, void* ctx);
  // Newest first: every readable record with seq < beforeSeq (pending included). cb returns false to stop.
  void forEachBack(uint32_t beforeSeq, RecordFn cb, void* ctx);
#ifdef YM_HOST_TEST
  // Up to n newest readable records, oldest first (host tests only).
  void readLast(size_t n, std::vector<LogRecord>& out);
#endif

  // unsent and the rest; unsent() costs no flash read while everything stored is already sent (the usual state
  // with a working link); with a backlog one segment is read once and the count is then kept up to date.
  LogStats stats();
  uint32_t unsent();
  uint32_t writeErrors() const { return counters_.writeErrors; }
  uint32_t sentSeq() const { return sentSeq_; }
  uint32_t segmentCount() const { return (uint32_t)segs_.size(); }
  uint32_t maxSegments() const { return maxSegs_; }
#ifdef YM_HOST_TEST
  uint32_t unsentRecount() { return recountUnsent(); }  // the count without the RAM shortcut and the cache
  uint32_t unsentRecountOld();                          // the count of 3.6.1 (reads the whole segment), reference
#endif
  uint32_t epoch() const { return epoch_; }
  uint32_t nextSeq() const { return seq_; }

 private:
  struct Seg {
    uint32_t idx;
    uint32_t firstSeq;
    uint32_t count;    // records, including pending ones
    uint32_t written;  // records on storage
    bool created;      // file exists
    bool closed;       // never append (torn tail, foreign version)
    bool foreign;      // newer segment format: kept, not read
  };
  struct Pending {
    uint32_t idx;
    uint8_t bytes[kRecordSize];
  };

  void loadKeys();
  uint32_t newEpoch();
  void reserveIfNeeded();
  void pushRecord(const LogEventInput& ev, const Stamp& when);
  void startSegment();
  uint32_t unsentIn(const Seg& s);
  uint32_t evictOldest();
  void trimToMax();
  uint32_t scanLastValidSeq();
  bool readRecord(const Seg& s, uint32_t i, LogRecord& r);
  uint32_t recountUnsent();  // pending + newer segments + the readable unsent records of the segment at the cursor

  SegmentStore& st_;
  ykv::KvStore& kv_;
  LogConfig cfg_;
  std::vector<Seg> segs_;
  std::vector<Pending> pending_;
  uint32_t epoch_ = 0, seq_ = 1, seqResv_ = 0, sentSeq_ = 0, nextIdx_ = 0, maxSegs_ = kMinSegments;
  uint8_t pct_ = kLogPctDefault;
  LogStats counters_ = {};
  uint32_t maxStored_ = 0;     // newest seq known readable on storage (begin) or written by flush
  uint32_t unsentCache_ = 0;   // recountUnsent() kept up to date while unsentValid_ (used when sentSeq_ < maxStored_)
  bool unsentValid_ = false;
};

}  // namespace ylog
