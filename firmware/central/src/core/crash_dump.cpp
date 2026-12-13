#include "crash_dump.h"

#include <stdio.h>
#include <string.h>

#include "log_types.h"

namespace ycrash {

namespace {

Report unreadable(DumpSource& src, Report r, int32_t err) {
  r.found = Found::Unreadable;
  r.err = err;
  r.bits = ylog::CRASH_UNREADABLE;
  snprintf(r.line, sizeof(r.line), "%s", "a core dump was there but could not be read");
  src.erase();
  return r;
}

}  // namespace

Report readDump(DumpSource& src, const char* mySha) {
  Report r;
  if (!src.partitionFound()) return r;
  if (!src.readSizeWord(r.sizeWord)) return unreadable(src, r, -1);
  if (r.sizeWord == kBlankSize) return r;  // blank partition: no crash, nothing to erase
  int32_t c = src.imageCheck();
  if (c != 0) return unreadable(src, r, c);
  if (!src.summary(r.s)) return unreadable(src, r, 0);
  r.s.task[sizeof(r.s.task) - 1] = 0;
  r.s.elfSha[sizeof(r.s.elfSha) - 1] = 0;
  // Both are hex prefixes of the same kind of hash, of different lengths: compare the common part.
  size_t n = strlen(r.s.elfSha), m = mySha ? strlen(mySha) : 0;
  if (n > m) n = m;
  bool other = n > 0 && strncmp(mySha, r.s.elfSha, n) != 0;
  r.found = Found::Dump;
  r.bits = (other ? ylog::CRASH_OTHER_FIRMWARE : 0) | (r.s.btCorrupted ? ylog::CRASH_BT_CORRUPTED : 0);
  r.cause = (uint8_t)(r.s.cause > 255 ? 255 : r.s.cause);
  snprintf(r.line, sizeof(r.line), "task %s, PC 0x%08lx, cause %u%s", r.s.task[0] ? r.s.task : "?",
           (unsigned long)r.s.pc, (unsigned)r.cause, other ? " (another firmware build)" : "");
  src.erase();
  return r;
}

}  // namespace ycrash
