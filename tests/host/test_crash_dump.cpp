// Core dump at start (D114, fixed in 3.6.3): a blank partition is no dump and is not reported; a size that is
// garbage is "unreadable"; a readable dump gives task, PC, cause and the other-build bit. Each found dump is erased once.
#include "test.h"

#include <string.h>

#include "core/crash_dump.h"
#include "core/log_types.h"

using ycrash::Found;

namespace {

// The ESP-IDF side as core 3.3.12 behaves (libespcoredump.a): blank or out-of-range size -> INVALID_SIZE (0x104).
struct FakeDump : ycrash::DumpSource {
  bool present = true, readOk = true, summaryOk = true;
  uint32_t size = ycrash::kBlankSize;
  uint32_t partSize = 0x10000;
  bool crcOk = true;
  ycrash::Summary sum;
  int checks = 0, erases = 0;

  bool partitionFound() override { return present; }
  bool readSizeWord(uint32_t& s) override {
    s = size;
    return readOk;
  }
  int32_t imageCheck() override {
    ++checks;
    if (size == ycrash::kBlankSize || size < 4 || size > partSize) return 0x104;  // ESP_ERR_INVALID_SIZE
    return crcOk ? 0 : 0x109;                                                     // ESP_ERR_INVALID_CRC
  }
  bool summary(ycrash::Summary& s) override {
    s = sum;
    return summaryOk;
  }
  void erase() override {
    ++erases;
    size = ycrash::kBlankSize;  // esp_core_dump_image_erase() writes 0xFFFFFFFF back
  }
};

const char* kMine = "8d1f0c2ab39e4471";

}  // namespace

TEST(crash_dump_blank_partition_is_no_dump) {
  FakeDump d;  // erased partition, as after any earlier erase
  ycrash::Report r = ycrash::readDump(d, kMine);
  CHECK(r.found == Found::None);
  CHECK_EQ(r.bits, (uint8_t)0);
  CHECK_EQ(d.erases, 0);
  CHECK_EQ(d.checks, 0);
  CHECK(strcmp(r.line, "") == 0);
  // No coredump partition at all: no dump either.
  FakeDump none;
  none.present = false;
  CHECK(ycrash::readDump(none, kMine).found == Found::None);
}

TEST(crash_dump_garbage_size_is_unreadable_and_erased) {
  for (uint32_t size : {0u, 3u, 0x10001u, 0x7FFFFFFFu}) {
    FakeDump d;
    d.size = size;
    ycrash::Report r = ycrash::readDump(d, kMine);
    CHECK(r.found == Found::Unreadable);
    CHECK_EQ(r.bits, (uint8_t)ylog::CRASH_UNREADABLE);
    CHECK_EQ(r.err, (int32_t)0x104);
    CHECK_EQ(r.sizeWord, size);
    CHECK_EQ(d.erases, 1);
    CHECK(strcmp(r.line, "a core dump was there but could not be read") == 0);
    // The next start sees the erased partition: nothing more.
    CHECK(ycrash::readDump(d, kMine).found == Found::None);
    CHECK_EQ(d.erases, 1);
  }
  // A size in range with a bad checksum, a failed summary, a failed flash read: unreadable too.
  FakeDump crc;
  crc.size = 0x4000;
  crc.crcOk = false;
  CHECK(ycrash::readDump(crc, kMine).found == Found::Unreadable);
  CHECK_EQ(crc.erases, 1);
  FakeDump sum;
  sum.size = 0x4000;
  sum.summaryOk = false;
  ycrash::Report rs = ycrash::readDump(sum, kMine);
  CHECK(rs.found == Found::Unreadable);
  CHECK_EQ(rs.err, (int32_t)0);
  FakeDump rd;
  rd.readOk = false;
  CHECK(ycrash::readDump(rd, kMine).found == Found::Unreadable);
}

TEST(crash_dump_normal_dump_reports_task_pc_cause) {
  FakeDump d;
  d.size = 0x5a40;
  memcpy(d.sum.task, "t_sync", 7);
  d.sum.pc = 0x42001234;
  d.sum.cause = 29;
  memcpy(d.sum.elfSha, "8d1f0c2ab", 10);  // 9 hex chars in the dump (CONFIG_APP_RETRIEVE_LEN_ELF_SHA = 9)
  ycrash::Report r = ycrash::readDump(d, kMine);
  CHECK(r.found == Found::Dump);
  CHECK_EQ(r.bits, (uint8_t)0);  // same build: the common prefix matches
  CHECK_EQ(r.cause, (uint8_t)29);
  CHECK_EQ(r.s.pc, (uint32_t)0x42001234);
  CHECK(strcmp(r.line, "task t_sync, PC 0x42001234, cause 29") == 0);
  CHECK_EQ(d.erases, 1);
  CHECK(ycrash::readDump(d, kMine).found == Found::None);  // erased: reported once

  // Written by another build, damaged backtrace, a 16-char task name with no terminator, a cause above 255.
  FakeDump o;
  o.size = 0x5a40;
  memcpy(o.sum.task, "abcdefghijklmnopq", 17);  // the platform copies 16 bytes; readDump terminates
  o.sum.pc = 0x40379abc;
  o.sum.cause = 300;
  o.sum.btCorrupted = true;
  memcpy(o.sum.elfSha, "77aa0c2ab", 10);
  ycrash::Report ro = ycrash::readDump(o, kMine);
  CHECK(ro.found == Found::Dump);
  CHECK_EQ(ro.bits, (uint8_t)(ylog::CRASH_OTHER_FIRMWARE | ylog::CRASH_BT_CORRUPTED));
  CHECK_EQ(ro.cause, (uint8_t)255);
  CHECK(strcmp(ro.s.task, "abcdefghijklmnop") == 0);
  CHECK(strstr(ro.line, "(another firmware build)") != nullptr);

  // No ELF hash in the dump: not marked as another build.
  FakeDump u;
  u.size = 0x100;
  CHECK_EQ(ycrash::readDump(u, kMine).bits, (uint8_t)0);
}
