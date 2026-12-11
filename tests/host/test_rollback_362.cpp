// Rollback 3.6.2 -> 3.6.1 / 3.6.0 / 3.5.14 and back: the event log on flash and its NVS keys (ym-log/*) and the
// secrets (nvs_sec, ym-cred/*) keep their format. The 3.6.1 side is the real code of firmware 3.6.1
// (tests/host/legacy_361, the same files as in 3.6.0 and 3.5.14), compiled here in namespaces ylog361 / ycred361
// next to the current code; both work on one store.
#include <cstring>
#include <vector>

#include "core/cred_store.h"
#include "core/event_log.h"
#include "mem_kv_store.h"
#include "mem_seg_store.h"
#include "test.h"

#define ylog ylog361
#include "legacy_361/event_log.cpp"
#include "legacy_361/log_format.cpp"
#undef ylog
#define ycred ycred361
#include "legacy_361/cred_store.cpp"
#undef ycred

namespace o361 = ylog361;
namespace c361 = ycred361;

namespace {

uint32_t g_seed = 1;
uint32_t rnd() {
  g_seed = g_seed * 1103515245u + 12345u;
  return g_seed | 1u;
}
ylog::Stamp clockNew() { return ylog::Stamp{1700000000u, 2, 42}; }
o361::Stamp clockOld() { return o361::Stamp{1700000000u, 2, 42}; }

ylog::LogConfig cfgNew(uint16_t boot) {
  ylog::LogConfig c;
  c.deviceId = 0x9FD9EB64;
  c.bootId = boot;
  c.random32 = rnd;
  c.clock = clockNew;
  return c;
}
o361::LogConfig cfgOld(uint16_t boot) {
  o361::LogConfig c;
  c.deviceId = 0x9FD9EB64;
  c.bootId = boot;
  c.random32 = rnd;
  c.clock = clockOld;
  return c;
}

size_t capFor(uint32_t maxSegs) { return (size_t)maxSegs * ylog::kSegmentBytes * 100 / 60 + ylog::kSegmentBytes / 2; }

ylog::LogEventInput evNew(int32_t v) { return ylog::LogEventInput::make(ylog::EV_VALUE, ylog::SEV_INFO, 0x1234).measurement(v, 2, 1); }
o361::LogEventInput evOld(int32_t v) { return o361::LogEventInput::make(o361::EV_VALUE, o361::SEV_INFO, 0x1234).measurement(v, 2, 1); }

using Packed = std::vector<std::vector<uint8_t>>;

// Every readable record as its 32 bytes on flash, oldest first.
Packed recordsNew(ylog::EventLog& log) {
  Packed out;
  log.forEach(0, [](const ylog::LogRecord& r, void* c) {
    std::vector<uint8_t> b(ylog::kRecordSize);
    ylog::packRecord(r, b.data());
    static_cast<Packed*>(c)->push_back(b);
    return true;
  }, &out);
  return out;
}
Packed recordsOld(o361::EventLog& log) {
  Packed out;
  log.forEach(0, [](const o361::LogRecord& r, void* c) {
    std::vector<uint8_t> b(o361::kRecordSize);
    o361::packRecord(r, b.data());
    static_cast<Packed*>(c)->push_back(b);
    return true;
  }, &out);
  return out;
}

}  // namespace

// 3.6.2 writes (two segments, a sent cursor, a torn tail after a power cut), 3.6.1 starts on it: every record, the
// cursor and the unsent count are the same; 3.6.1 goes on writing and 3.6.2 starts on that again.
TEST(rollback_362_log_both_ways) {
  MemSegStore st(capFor(4));
  MemKvStore kv;
  g_seed = 1;
  Packed written;
  uint32_t unsentNew = 0, nextNew = 0;
  {
    ylog::EventLog log(st, kv);
    CHECK(log.begin(cfgNew(1)));
    for (int i = 0; i < 3000; ++i) log.append(evNew(i), ylog::Stamp{0, 0, (uint32_t)i});
    CHECK(log.flush());
    CHECK(log.markSent(1234));
    for (int i = 0; i < 5; ++i) log.append(evNew(i), ylog::Stamp{0, 0, 9});
    st.tearNextWriteAt = (int)(2 * ylog::kRecordSize + 7);  // power cut in the middle of the last write
    CHECK(!log.flush());
    written = recordsNew(log);
    unsentNew = log.unsent();
    CHECK_EQ(unsentNew, log.unsentRecountOld());
    nextNew = log.nextSeq();
  }
  Packed afterOld;
  uint32_t unsentOld = 0;
  {
    o361::EventLog old(st, kv);  // the rolled-back firmware starts
    CHECK(old.begin(cfgOld(2)));
    Packed seen = recordsOld(old);
    // 3.6.1 finds the two whole records of the torn write too (its begin counts whole records on flash).
    CHECK(seen.size() >= written.size());
    CHECK(std::equal(written.begin(), written.end(), seen.begin()));
    CHECK_EQ(old.stats().sentSeq, 1234u);
    CHECK(old.nextSeq() >= nextNew);
    for (int i = 0; i < 500; ++i) old.append(evOld(i), o361::Stamp{0, 0, (uint32_t)i});
    CHECK(old.flush());
    CHECK(old.markSent(2000));
    afterOld = recordsOld(old);
    unsentOld = old.stats().unsent;
  }
  ylog::EventLog log(st, kv);  // and 3.6.2 again
  CHECK(log.begin(cfgNew(3)));
  CHECK(recordsNew(log) == afterOld);
  CHECK_EQ(log.stats().sentSeq, 2000u);
  CHECK_EQ(log.unsent(), unsentOld);
  CHECK_EQ(log.unsentRecountOld(), unsentOld);
  (void)unsentNew;
}

// The same work on 3.6.1 and 3.6.2 leaves byte-identical files and NVS keys: the format did not change.
TEST(rollback_362_log_format_identical) {
  MemSegStore stN(capFor(3)), stO(capFor(3));
  MemKvStore kvN, kvO;
  g_seed = 5;
  {
    ylog::EventLog log(stN, kvN);
    CHECK(log.begin(cfgNew(1)));
    for (int i = 0; i < 4500; ++i) log.append(evNew(i * 7), ylog::Stamp{1700000000u + i, 2, (uint32_t)i});
    CHECK(log.flush());
    CHECK(log.markSent(3001));
    CHECK(log.setLogPct(30));
    for (int i = 0; i < 40; ++i) log.append(evNew(i), ylog::Stamp{0, 0, 5});
    CHECK(log.flush());
    CHECK(log.clear());
    for (int i = 0; i < 10; ++i) log.append(evNew(i), ylog::Stamp{0, 1, 6});
    CHECK(log.flush());
  }
  g_seed = 5;
  {
    o361::EventLog log(stO, kvO);
    CHECK(log.begin(cfgOld(1)));
    for (int i = 0; i < 4500; ++i) log.append(evOld(i * 7), o361::Stamp{1700000000u + i, 2, (uint32_t)i});
    CHECK(log.flush());
    CHECK(log.markSent(3001));
    CHECK(log.setLogPct(30));
    for (int i = 0; i < 40; ++i) log.append(evOld(i), o361::Stamp{0, 0, 5});
    CHECK(log.flush());
    CHECK(log.clear());
    for (int i = 0; i < 10; ++i) log.append(evOld(i), o361::Stamp{0, 1, 6});
    CHECK(log.flush());
  }
  CHECK(stN.files == stO.files);
  CHECK_EQ(kvN.items.size(), kvO.items.size());
  bool same = true;
  for (auto& it : kvN.items) {
    auto o = kvO.items.find(it.first);
    same &= o != kvO.items.end() && o->second.type == it.second.type && o->second.bytes == it.second.bytes;
  }
  CHECK(same);
}

// Secrets: what 3.6.2 stores (device key, AP and Wi-Fi passwords, schema), 3.6.1 reads; what 3.6.1 changes after a
// rollback, 3.6.2 reads; the key made by either is the key the other uses.
TEST(rollback_362_secrets_both_ways) {
  MemKvStore kv;
  const char* key = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";  // test value  gitleaks:allow
  {
    ycred::CredStore c(kv);
    CHECK(c.begin() == ycred::State::Fresh);
    CHECK(c.set(ycred::CRED_SERVER_TOKEN, key));
    CHECK(c.setApPassword("Harbour-2026"));
    CHECK(c.set(ycred::wifiPass(3), "marina-pass"));
  }
  {
    c361::CredStore o(kv);
    CHECK(o.begin() == c361::State::Current);
    char b[80];
    CHECK(o.get(c361::CRED_SERVER_TOKEN, b, sizeof(b)) && !strcmp(b, key));
    CHECK(o.get(c361::CRED_AP_PASS, b, sizeof(b)) && !strcmp(b, "Harbour-2026"));
    CHECK(o.get(c361::wifiPass(3), b, sizeof(b)) && !strcmp(b, "marina-pass"));
    CHECK(o.set(c361::wifiPass(4), "second-pass"));
    CHECK(o.factoryReset());  // 3.6.1 reset: passwords go, the key stays
  }
  ycred::CredStore c(kv);
  CHECK(c.begin() == ycred::State::Current);
  char b[80];
  CHECK(c.read(ycred::CRED_SERVER_TOKEN, b, sizeof(b)) == ykv::Result::Ok && !strcmp(b, key));
  CHECK(c.read(ycred::wifiPass(4), b, sizeof(b)) == ykv::Result::NotFound);
  CHECK(c.read(ycred::CRED_AP_PASS, b, sizeof(b)) == ykv::Result::NotFound);
  // The same calls leave the same keys and bytes in both firmwares.
  MemKvStore kvN, kvO;
  ycred::CredStore n(kvN);
  c361::CredStore o(kvO);
  n.begin();
  o.begin();
  n.set(ycred::CRED_SERVER_TOKEN, key);
  o.set(c361::CRED_SERVER_TOKEN, key);
  n.set(ycred::wifiPass(19), "last-slot-pass");
  o.set(c361::wifiPass(19), "last-slot-pass");
  bool same = kvN.items.size() == kvO.items.size();
  for (auto& it : kvN.items) {
    auto x = kvO.items.find(it.first);
    same &= x != kvO.items.end() && x->second.type == it.second.type && x->second.bytes == it.second.bytes;
  }
  CHECK(same);
}

// The records new in 3.6.2 (57 STORAGE_FAULT, 58 CRASH_DUMP, WATCHDOG_RESET value 3) are plain records to 3.6.1: it
// reads them byte for byte, counts them unsent and sends them like any other.
TEST(rollback_362_new_record_types_read_by_361) {
  MemSegStore st(capFor(4));
  MemKvStore kv;
  g_seed = 7;
  Packed written;
  {
    ylog::EventLog log(st, kv);
    CHECK(log.begin(cfgNew(1)));
    log.append(ylog::LogEventInput::make(ylog::EV_STORAGE_FAULT, ylog::SEV_WARN, ylog::SRC_PART_NVS_SEC)
                   .storageFault(0x110d, ylog::STORAGE_KEPT), clockNew());
    log.append(ylog::LogEventInput::make(ylog::EV_CRASH_DUMP, ylog::SEV_WARN, 6)
                   .crashDump(0x42001234u, 29, ylog::CRASH_OTHER_FIRMWARE), clockNew());
    log.append(ylog::LogEventInput::make(ylog::EV_WATCHDOG_RESET, ylog::SEV_WARN, 6).value(ylog::WDT_SOFT_SYNC), clockNew());
    CHECK(log.flush());
    written = recordsNew(log);
  }
  CHECK_EQ(written.size(), (size_t)3);
  o361::EventLog old(st, kv);
  CHECK(old.begin(cfgOld(2)));
  CHECK(recordsOld(old) == written);
  CHECK_EQ(old.stats().unsent, (uint32_t)3);
  struct T { std::vector<uint8_t> types; } t;
  old.forEach(0, [](const o361::LogRecord& r, void* c) {
    static_cast<T*>(c)->types.push_back(r.type);
    return true;
  }, &t);
  CHECK(t.types == std::vector<uint8_t>({57, 58, 54}));
}
