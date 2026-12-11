#include <cstring>
#include <vector>

#include "core/event_log.h"
#include "mem_kv_store.h"
#include "mem_seg_store.h"
#include "test.h"

using namespace ylog;

namespace {

uint32_t g_rand = 1;
uint32_t rnd() { g_rand = g_rand * 1103515245u + 12345u; return g_rand | 1u; }
Stamp clockNow() { return Stamp{1700000000u, 2, 42}; }

LogConfig config(uint16_t boot = 1) {
  LogConfig c;
  c.deviceId = 0x9FD9EB64;
  c.bootId = boot;
  c.random32 = rnd;
  c.clock = clockNow;
  return c;
}

// Capacity for a given max segment count at the default 60 %.
size_t capFor(uint32_t maxSegs) { return (size_t)maxSegs * kSegmentBytes * 100 / 60 + kSegmentBytes / 2; }

LogEventInput ev(int32_t v) { return LogEventInput::make(EV_VALUE, SEV_INFO, 0x1234).measurement(v, 2, 1); }
Stamp at(uint32_t up) { return Stamp{0, 0, up}; }

std::vector<LogRecord> all(EventLog& log) {
  std::vector<LogRecord> out;
  log.forEach(0, [](const LogRecord& r, void* ctx) {
    static_cast<std::vector<LogRecord>*>(ctx)->push_back(r);
    return true;
  }, &out);
  return out;
}

bool strictlyIncreasing(const std::vector<LogRecord>& v) {
  for (size_t i = 1; i < v.size(); ++i)
    if (v[i].seq <= v[i - 1].seq) return false;
  return true;
}

}  // namespace

TEST(log_fresh_start) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  EventLog log(st, kv);
  CHECK(log.begin(config()));
  uint32_t e = 0, resv = 0, sent = 99;
  CHECK(kv.getU32("ym-log", "epoch", e) && e != 0);
  CHECK(kv.getU32("ym-log", "sent_seq", sent) && sent == 0);
  CHECK(kv.getU32("ym-log", "seq_resv", resv));
  CHECK_EQ(log.nextSeq(), 1u);
  CHECK_EQ(resv, 1u + kSeqReserveBlock);
  CHECK_EQ(log.stats().maxSegments, 10u);
  CHECK(st.files.empty());  // nothing written until the first flush
}

TEST(log_append_flush_readback_fields) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config(7));
  CHECK_EQ(log.append(ev(12650), Stamp{1700000100u, 1, 3600}), 1u);
  LogEventInput ref = ev(13000);
  ref.flags = LF_REFERENCE | LF_TRUST_MASK;  // trust bits from the producer are ignored
  CHECK_EQ(log.append(ref, at(3601)), 2u);
  CHECK(log.flush());
  CHECK_EQ(st.files.size(), (size_t)1);
  CHECK_EQ(st.files.begin()->second.size(), kHeaderSize + 2 * kRecordSize);
  auto r = all(log);
  CHECK_EQ(r.size(), (size_t)2);
  CHECK_EQ(r[0].seq, 1u);
  CHECK_EQ(r[0].utc, 1700000100u);
  CHECK_EQ(r[0].timeTrust(), 1);
  CHECK_EQ(r[0].uptimeS, 3600u);
  CHECK_EQ(r[0].bootId, 7);
  CHECK_EQ(r[0].source, 0x1234u);
  CHECK_EQ((int32_t)getU32(r[0].data), 12650);
  CHECK_EQ(r[1].flags, LF_REFERENCE);  // trust 0 from the stamp, REFERENCE kept
  SegmentHeader h;
  CHECK(unpackHeader(st.files.begin()->second.data(), h) == HeaderCheck::Ok);
  CHECK_EQ(h.firstSeq, 1u);
  CHECK_EQ(h.epoch, log.epoch());
  CHECK_EQ(h.deviceId, 0x9FD9EB64u);
}

TEST(log_pending_records_are_visible_before_flush) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config());
  log.append(ev(1), at(1));
  log.append(ev(2), at(2));
  CHECK_EQ(all(log).size(), (size_t)2);
  std::vector<LogRecord> last;
  log.readLast(1, last);
  CHECK(last.size() == 1 && last[0].seq == 2);
}

TEST(log_seq_reservation_writes_nvs_once_per_block) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config());
  int before = kv.writes["ym-log/seq_resv"];
  for (int i = 0; i < 5000; ++i) log.append(ev(i), at(i));
  log.flush();
  int during = kv.writes["ym-log/seq_resv"] - before;
  // begin() reserved 1..1024; seq 1025, 2049, 3073 and 4097 each start a new block.
  CHECK_EQ(during, 4);
}

TEST(log_power_cut_loses_unflushed_but_never_reuses_seq) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  uint32_t lastFlushed, lastAssigned;
  {
    EventLog log(st, kv);
    log.begin(config(1));
    for (int i = 0; i < 10; ++i) log.append(ev(i), at(i));
    log.flush();
    lastFlushed = log.nextSeq() - 1;
    for (int i = 0; i < 5; ++i) lastAssigned = log.append(ev(100 + i), at(100));  // never flushed
  }
  EventLog log(st, kv);  // "reboot" after power loss
  CHECK(log.begin(config(2)));
  auto r = all(log);
  CHECK_EQ(r.size(), (size_t)10);
  CHECK_EQ(r.back().seq, lastFlushed);
  uint32_t s = log.append(ev(7), at(1));
  CHECK(s > lastAssigned);       // unflushed numbers are skipped, not reused
  CHECK_EQ(s, 1u + kSeqReserveBlock);  // jumps to the reserved bound
  log.flush();
  CHECK(strictlyIncreasing(all(log)));
}

TEST(log_reboots_continue_in_same_segment_and_seq_increases) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  std::vector<uint32_t> seqs;
  for (int boot = 1; boot <= 4; ++boot) {
    EventLog log(st, kv);
    CHECK(log.begin(config((uint16_t)boot)));
    for (int i = 0; i < 3; ++i) seqs.push_back(log.append(ev(i), at(i)));
    log.flush();
  }
  CHECK_EQ(st.files.size(), (size_t)1);  // clean tail: appends go on in the same segment
  EventLog log(st, kv);
  log.begin(config(5));
  auto r = all(log);
  CHECK_EQ(r.size(), (size_t)12);
  CHECK(strictlyIncreasing(r));
  for (size_t i = 0; i < r.size(); ++i) CHECK_EQ(r[i].seq, seqs[i]);
  CHECK_EQ(r[11].bootId, 4);
}

TEST(log_torn_tail_record_is_dropped_and_segment_closed) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  uint32_t assigned = 0;
  {
    EventLog log(st, kv);
    log.begin(config(1));
    for (int i = 0; i < 4; ++i) log.append(ev(i), at(i));
    log.flush();
    log.append(ev(50), at(50));
    assigned = log.append(ev(51), at(51));
    st.tearNextWriteAt = 40;  // power cut: 1 full record + 8 bytes reach the flash
    CHECK(!log.flush());
  }
  EventLog log(st, kv);
  CHECK(log.begin(config(2)));
  auto r = all(log);
  CHECK_EQ(r.size(), (size_t)5);  // 4 + the one complete record of the torn batch
  CHECK(strictlyIncreasing(r));
  uint32_t s = log.append(ev(9), at(9));
  CHECK(s > assigned);
  log.flush();
  CHECK_EQ(st.files.size(), (size_t)2);  // torn segment is never appended to again
  CHECK_EQ(all(log).size(), (size_t)6);
}

TEST(log_torn_header_segment_is_removed) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  {
    EventLog log(st, kv);
    log.begin(config(1));
    log.append(ev(1), at(1));
    st.tearNextWriteAt = 20;  // file creation interrupted inside the header
    CHECK(!log.flush());
  }
  EventLog log(st, kv);
  CHECK(log.begin(config(2)));
  CHECK_EQ(log.stats().removedTorn, 1u);
  CHECK(st.files.empty());
  log.append(ev(2), at(2));
  CHECK(log.flush());
  CHECK_EQ(all(log).size(), (size_t)1);
}

TEST(log_write_error_in_session_keeps_ring_consistent) {
  MemSegStore st(capFor(3));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config());
  log.append(ev(1), at(1));
  st.failNextWrite = true;  // create fails without leaving a file
  CHECK(!log.flush());
  CHECK_EQ(log.stats().segments, 0u);
  CHECK_EQ(log.stats().writeErrors, 1u);
  log.append(ev(2), at(2));
  CHECK(log.flush());
  CHECK_EQ(log.stats().segments, 1u);
}

TEST(log_corrupted_record_in_the_middle_is_skipped) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  {
    EventLog log(st, kv);
    log.begin(config());
    for (int i = 0; i < 5; ++i) log.append(ev(i), at(i));
    log.flush();
  }
  st.files.begin()->second[kHeaderSize + 2 * kRecordSize + 10] ^= 0xFF;  // bit rot in record #3
  EventLog log(st, kv);
  log.begin(config(2));
  auto r = all(log);
  CHECK_EQ(r.size(), (size_t)4);
  CHECK(r[2].seq == 4 && r[1].seq == 2);
}

TEST(log_ring_limit_from_partition_size) {
  CHECK_EQ(maxSegmentsFor(10032 * 1024, 60), 94u);  // the real LittleFS partition
  CHECK_EQ(maxSegmentsFor(10032 * 1024, 20), 31u);
  CHECK_EQ(maxSegmentsFor(10032 * 1024, 80), 125u);
  CHECK_EQ(maxSegmentsFor(64 * 1024, 60), kMinSegments);
}

TEST(log_ring_overwrite_reports_unsent_records) {
  MemSegStore st(capFor(3));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config());
  CHECK_EQ(log.stats().maxSegments, 3u);
  for (uint32_t i = 0; i < 3 * kRecordsPerSegment; ++i) log.append(ev((int32_t)i), at(i));
  log.flush();
  CHECK_EQ(st.files.size(), (size_t)3);
  uint32_t trigger = log.append(ev(-1), at(9999));  // needs a 4th segment
  log.flush();
  CHECK_EQ(st.files.size(), (size_t)3);
  LogStats s = log.stats();
  CHECK_EQ(s.overwrittenUnsent, kRecordsPerSegment);
  auto r = all(log);
  CHECK(strictlyIncreasing(r));
  // The newest segment starts with LOG_OVERWRITTEN_UNSENT, then the record that caused it.
  const LogRecord& over = r[r.size() - 2];
  CHECK_EQ(over.type, EV_LOG_OVERWRITTEN_UNSENT);
  CHECK_EQ(getU32(over.data), kRecordsPerSegment);
  CHECK_EQ(over.utc, 1700000000u);  // stamped by the log's own clock
  CHECK_EQ(r.back().seq, trigger);
  CHECK_EQ(r.front().seq, kRecordsPerSegment + 1);  // the oldest segment is gone
}

TEST(log_ring_overwrite_counts_only_unsent) {
  MemSegStore st(capFor(3));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config());
  for (uint32_t i = 0; i < 3 * kRecordsPerSegment; ++i) log.append(ev((int32_t)i), at(i));
  log.flush();
  CHECK(log.markSent(1000));  // first 1000 of the oldest segment were delivered
  log.append(ev(-1), at(1));
  log.flush();
  CHECK_EQ(log.stats().overwrittenUnsent, kRecordsPerSegment - 1000);
}

TEST(log_ring_overwrite_silent_when_all_sent) {
  MemSegStore st(capFor(3));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config());
  for (uint32_t i = 0; i < 3 * kRecordsPerSegment; ++i) log.append(ev((int32_t)i), at(i));
  log.flush();
  CHECK(log.markSent(3 * kRecordsPerSegment));
  log.append(ev(-1), at(1));
  log.flush();
  CHECK_EQ(log.stats().overwrittenUnsent, 0u);
  for (auto& rec : all(log)) CHECK(rec.type != EV_LOG_OVERWRITTEN_UNSENT);
}

TEST(log_pct_change_trims_and_persists) {
  MemSegStore st(capFor(10) * 3);  // ~30 segments at 60 %
  MemKvStore kv;
  {
    EventLog log(st, kv);
    log.begin(config());
    uint32_t max60 = log.stats().maxSegments;
    for (uint32_t i = 0; i < 12 * kRecordsPerSegment; ++i) log.append(ev((int32_t)i), at(i));
    log.flush();
    CHECK_EQ(st.files.size(), (size_t)12);
    CHECK(!log.setLogPct(19));
    CHECK(!log.setLogPct(81));
    CHECK(log.setLogPct(20));
    uint32_t max20 = log.stats().maxSegments;
    CHECK(max20 < max60);
    CHECK_EQ(max20, 10u);
    log.flush();
    CHECK(st.files.size() <= (size_t)max20);
    CHECK(log.stats().overwrittenUnsent >= 2 * kRecordsPerSegment);
  }
  uint8_t pct = 0;
  CHECK(kv.getU8("ym-log", "log_pct", pct) && pct == 20);
  EventLog log(st, kv);
  log.begin(config(2));
  CHECK_EQ(log.stats().logPct, 20);
}

TEST(log_mark_sent_is_monotonic_and_persisted) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  {
    EventLog log(st, kv);
    log.begin(config());
    for (int i = 0; i < 20; ++i) log.append(ev(i), at(i));
    log.flush();
    CHECK_EQ(log.stats().unsent, 20u);
    CHECK(log.markSent(12));
    CHECK(log.markSent(5));        // going back is ignored
    CHECK(!log.markSent(500));     // not handed out yet
    CHECK_EQ(log.stats().sentSeq, 12u);
    CHECK_EQ(log.stats().unsent, 8u);
  }
  EventLog log(st, kv);
  log.begin(config(2));
  CHECK_EQ(log.stats().sentSeq, 12u);
  CHECK_EQ(log.stats().unsent, 8u);
}

TEST(log_clear_starts_new_epoch_and_keeps_seq_growing) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config());
  for (int i = 0; i < 3000; ++i) log.append(ev(i), at(i));
  log.flush();
  log.markSent(100);
  uint32_t oldEpoch = log.epoch(), before = log.nextSeq();
  CHECK(log.clear());
  CHECK(log.epoch() != oldEpoch);
  uint32_t e = 0, sent = 1;
  CHECK(kv.getU32("ym-log", "epoch", e) && e == log.epoch());
  CHECK(kv.getU32("ym-log", "sent_seq", sent) && sent == 0);
  auto r = all(log);
  CHECK_EQ(r.size(), (size_t)1);
  CHECK_EQ(r[0].type, EV_LOG_CLEARED);
  CHECK_EQ(getU32(r[0].data), log.epoch());
  CHECK(r[0].seq >= before);  // numbers are never reset
  CHECK_EQ(st.files.size(), (size_t)1);
}

TEST(log_crash_during_clear_removes_stale_segments_on_boot) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  {
    EventLog log(st, kv);
    log.begin(config());
    for (int i = 0; i < 10; ++i) log.append(ev(i), at(i));
    log.flush();
  }
  // clear() wrote the new epoch, then power was lost before the files were removed.
  kv.setU32("ym-log", "sent_seq", 0);
  kv.setU32("ym-log", "epoch", 0x0BADF00D);
  EventLog log(st, kv);
  CHECK(log.begin(config(2)));
  CHECK_EQ(log.stats().removedStale, 1u);
  CHECK(st.files.empty());
  CHECK(all(log).empty());
  uint32_t s = log.append(ev(1), at(1));
  CHECK(s > 10u);  // seq_resv still protects the numbering
}

TEST(log_crash_after_cursor_reset_only_resends) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  {
    EventLog log(st, kv);
    log.begin(config());
    for (int i = 0; i < 10; ++i) log.append(ev(i), at(i));
    log.flush();
    log.markSent(10);
  }
  kv.setU32("ym-log", "sent_seq", 0);  // clear() got this far, epoch unchanged
  EventLog log(st, kv);
  log.begin(config(2));
  CHECK_EQ(all(log).size(), (size_t)10);  // data kept
  CHECK_EQ(log.stats().unsent, 10u);       // will be sent again; the server drops duplicates
}

TEST(log_segment_from_newer_firmware_is_kept_but_not_read) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  {
    EventLog log(st, kv);
    log.begin(config());
    for (int i = 0; i < 3; ++i) log.append(ev(i), at(i));
    log.flush();
  }
  SegmentHeader h;
  h.version = 2;
  h.epoch = 1;
  h.firstSeq = 100;
  h.index = 50;
  std::vector<uint8_t> f(kHeaderSize + kRecordSize, 0xAB);
  packHeader(h, f.data());
  st.files[50] = f;  // a rollback after newer firmware wrote a new-format segment
  EventLog log(st, kv);
  CHECK(log.begin(config(2)));
  CHECK_EQ(log.stats().foreignSegments, 1u);
  CHECK(st.files.count(50) == 1);
  CHECK_EQ(all(log).size(), (size_t)3);
  log.append(ev(9), at(9));
  log.flush();
  CHECK(st.files[50].size() == kHeaderSize + kRecordSize);  // never appended to
  CHECK(strictlyIncreasing(all(log)));
}

TEST(log_record_of_unknown_version_is_skipped) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  {
    EventLog log(st, kv);
    log.begin(config());
    for (int i = 0; i < 3; ++i) log.append(ev(i), at(i));
    log.flush();
  }
  LogRecord fut;
  fut.version = 2;
  fut.seq = 3;
  uint8_t b[kRecordSize];
  packRecord(fut, b);
  std::memcpy(st.files.begin()->second.data() + kHeaderSize + 2 * kRecordSize, b, kRecordSize);
  EventLog log(st, kv);
  log.begin(config(2));
  CHECK_EQ(all(log).size(), (size_t)2);
}

TEST(log_read_last_across_segments) {
  MemSegStore st(capFor(5));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config());
  for (uint32_t i = 0; i < kRecordsPerSegment + 10; ++i) log.append(ev((int32_t)i), at(i));
  log.flush();
  log.append(ev(-5), at(1));  // pending
  std::vector<LogRecord> last;
  log.readLast(20, last);
  CHECK_EQ(last.size(), (size_t)20);
  CHECK(strictlyIncreasing(last));
  CHECK_EQ(last.back().seq, kRecordsPerSegment + 11);
  CHECK_EQ(last.front().seq, kRecordsPerSegment - 8);
}

TEST(log_for_each_from_seq_skips_old_segments) {
  MemSegStore st(capFor(5));
  MemKvStore kv;
  EventLog log(st, kv);
  log.begin(config());
  for (uint32_t i = 0; i < 2 * kRecordsPerSegment + 5; ++i) log.append(ev((int32_t)i), at(i));
  log.flush();
  struct Ctx { uint32_t first = 0, n = 0; } c;
  log.forEach(2 * kRecordsPerSegment + 1, [](const LogRecord& r, void* p) {
    Ctx* x = static_cast<Ctx*>(p);
    if (!x->n) x->first = r.seq;
    ++x->n;
    return true;
  }, &c);
  CHECK_EQ(c.first, 2 * kRecordsPerSegment + 1);
  CHECK_EQ(c.n, 5u);
}

// Newest first across segments, restarts (seq gaps) and pending records; resumable by beforeSeq (D100).
TEST(log_for_each_back_newest_first_resumable) {
  MemSegStore st(capFor(10));
  MemKvStore kv;
  std::vector<LogRecord> fwd;
  {
    EventLog log(st, kv);
    log.begin(config(1));
    for (int i = 0; i < 3000; ++i) log.append(ev(i), at(i));  // more than one segment
    log.flush();
  }
  EventLog log(st, kv);
  log.begin(config(2));  // restart: seq jumps to the reservation
  for (int i = 0; i < 100; ++i) log.append(ev(5000 + i), at(i));
  log.flush();
  for (int i = 0; i < 5; ++i) log.append(ev(9000 + i), at(i));  // pending, not flushed
  fwd = all(log);
  CHECK_EQ(fwd.size(), (size_t)3105);
  struct Ctx {
    std::vector<LogRecord> v;
    size_t left;
  };
  // Whole log in one go.
  Ctx c{{}, SIZE_MAX};
  log.forEachBack(log.nextSeq(), [](const LogRecord& r, void* p) {
    static_cast<Ctx*>(p)->v.push_back(r);
    return true;
  }, &c);
  CHECK_EQ(c.v.size(), fwd.size());
  bool same = c.v.size() == fwd.size();
  for (size_t i = 0; same && i < fwd.size(); ++i) same = c.v[i].seq == fwd[fwd.size() - 1 - i].seq;
  CHECK(same);
  // In chunks of 77, continuing below the last seq seen.
  Ctx d{{}, 0};
  uint32_t before = log.nextSeq();
  for (int guard = 0; guard < 100; ++guard) {
    d.left = 77;
    size_t had = d.v.size();
    log.forEachBack(before, [](const LogRecord& r, void* p) {
      Ctx& x = *static_cast<Ctx*>(p);
      x.v.push_back(r);
      return --x.left > 0;
    }, &d);
    if (d.v.size() == had) break;
    before = d.v.back().seq;
  }
  CHECK_EQ(d.v.size(), fwd.size());
  same = d.v.size() == fwd.size();
  for (size_t i = 0; same && i < fwd.size(); ++i) same = d.v[i].seq == fwd[fwd.size() - 1 - i].seq;
  CHECK(same);
}

// ---------- unsent count without reading the flash (3.6.2) ----------

// Steady state with a working link: everything stored is sent; the count comes from RAM (no read of the store).
TEST(log_unsent_no_flash_read_when_everything_stored_is_sent) {
  MemSegStore st(capFor(4));
  MemKvStore kv;
  EventLog log(st, kv);
  CHECK(log.begin(config()));
  for (int round = 0; round < 50; ++round) {
    for (int i = 0; i < 7; ++i) log.append(ev(i), at(i));
    int r0 = st.reads;
    CHECK_EQ(log.unsent(), 7u);          // pending, not flushed yet: from RAM
    CHECK(log.markSent(log.nextSeq() - 1));  // the sync usually sends records before the 5-s flush
    CHECK_EQ(log.unsent(), 0u);
    CHECK(log.flush());
    CHECK_EQ(log.stats().unsent, 0u);
    CHECK_EQ(st.reads, r0);              // none of the calls above read the store
    for (int i = 0; i < 7; ++i) log.append(ev(i), at(i));
    CHECK(log.flush());
    int r1 = st.reads;
    CHECK_EQ(log.stats().unsent, 7u);    // stored before it was sent: only its unsent tail is read
    CHECK_EQ(log.unsent(), 7u);
    CHECK(st.reads - r1 <= 1);           // one chunk (32 records) at most, then kept
    CHECK(log.markSent(log.nextSeq() - 1));
    CHECK_EQ(log.unsent(), 0u);
  }
  CHECK_EQ(log.unsentRecountOld(), 0u);
}

// With a backlog the segment at the cursor is read once; new records then only count up.
TEST(log_unsent_backlog_reads_once_then_counts) {
  MemSegStore st(capFor(4));
  MemKvStore kv;
  EventLog log(st, kv);
  CHECK(log.begin(config()));
  for (int i = 0; i < 3000; ++i) log.append(ev(i), at(i));  // two segments
  CHECK(log.flush());
  CHECK(log.markSent(100));
  int r0 = st.reads;
  CHECK_EQ(log.unsent(), 2900u);
  int r1 = st.reads;
  CHECK(r1 > r0);  // the segment at the cursor was read
  CHECK_EQ(log.unsent(), 2900u);
  for (int i = 0; i < 10; ++i) log.append(ev(i), at(i));
  CHECK(log.flush());
  CHECK_EQ(log.stats().unsent, 2910u);
  CHECK_EQ(st.reads, r1);  // counted up, no new read
  CHECK_EQ(log.unsentRecountOld(), 2910u);
}

// Random work, power cuts, write failures, size changes and clears: the count always equals the full count.
TEST(log_unsent_equals_full_count_under_random_work) {
  MemSegStore st(capFor(3));
  MemKvStore kv;
  uint32_t seed = 7;
  auto next = [&](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
  uint16_t boot = 1;
  auto* log = new EventLog(st, kv);
  CHECK(log->begin(config(boot)));
  uint32_t mismatches = 0;
  for (int step = 0; step < 1500; ++step) {
    switch (next(20)) {
      case 0: case 1: case 2: case 3: case 4: case 5: case 6: {
        uint32_t n = 1 + next(120);
        for (uint32_t i = 0; i < n; ++i) log->append(ev((int32_t)i), at(step));
        break;
      }
      case 7: case 8: case 9: case 10:
        log->flush();
        break;
      case 11:
        st.failNextWrite = true;
        log->flush();
        break;
      case 12:
        st.tearNextWriteAt = (int)(next(3) * kRecordSize + next(kRecordSize));
        log->flush();
        break;
      case 13: case 14: case 15: {
        uint32_t s = log->stats().sentSeq, top = log->nextSeq() - 1;
        if (top > s) log->markSent(next(2) ? top : s + 1 + next(top - s));
        break;
      }
      case 16:  // power cut: pending records are lost
        delete log;
        log = new EventLog(st, kv);
        CHECK(log->begin(config(++boot)));
        break;
      case 17:
        log->setLogPct((uint8_t)(20 + next(61)));
        break;
      case 18:
        if (next(10) == 0) log->clear();
        break;
      default: {  // a sync cycle: read what is unsent, mark it sent
        uint32_t s = log->stats().sentSeq, last = 0;
        log->forEach(s + 1, [](const LogRecord& r, void* c) { *static_cast<uint32_t*>(c) = r.seq; return true; }, &last);
        if (last) log->markSent(last);
        break;
      }
    }
    uint32_t fast = log->unsent(), full = log->unsentRecountOld();
    CHECK_EQ(log->unsentRecount(), full);
    if (fast != full) {
      if (!mismatches) std::printf("  step %d: unsent %u, full count %u\n", step, (unsigned)fast, (unsigned)full);
      ++mismatches;
    }
    CHECK_EQ(log->stats().unsent, full);
  }
  CHECK_EQ(mismatches, 0u);
  delete log;
}
