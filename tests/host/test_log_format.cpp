#include <cstring>

#include "core/log_format.h"
#include "core/log_types.h"
#include "test.h"

using namespace ylog;

static LogRecord sample() {
  LogRecord r;
  r.type = EV_VALUE;
  r.seq = 0x01020304;
  r.utc = 0x6A6B6C6D;
  r.uptimeS = 0x00000E10;
  r.bootId = 0xBEEF;
  r.flags = LF_REFERENCE | (2 << LF_TRUST_SHIFT);
  r.severity = SEV_WARN;
  r.source = 0xA1B2C3D4;
  LogEventInput e = LogEventInput::make(EV_VALUE).measurement(12650, 2, 1);
  std::memcpy(r.data, e.data, 6);
  return r;
}

TEST(format_crc16_ccitt_false_check_value) {
  const char* s = "123456789";
  CHECK_EQ(crc16((const uint8_t*)s, 9), 0x29B1);
}

TEST(format_record_is_32_bytes_with_documented_layout) {
  uint8_t b[kRecordSize];
  packRecord(sample(), b);
  const uint8_t expect[30] = {
      0x59, 0x4C,              // magic "YL"
      0x01,                    // version
      13,                      // type VALUE
      0x04, 0x03, 0x02, 0x01,  // seq
      0x6D, 0x6C, 0x6B, 0x6A,  // utc
      0x10, 0x0E, 0x00, 0x00,  // uptime 3600
      0xEF, 0xBE,              // boot_id
      0x24,                    // flags: REFERENCE | trust 2
      0x01,                    // severity
      0xD4, 0xC3, 0xB2, 0xA1,  // source
      0x6A, 0x31, 0x00, 0x00,  // value_milli 12650
      0x02, 0x01,              // metric, unit
  };
  CHECK(std::memcmp(b, expect, 30) == 0);
  CHECK_EQ((b[30] | (b[31] << 8)), crc16(b, 30));
  CHECK_EQ(kRecordsPerSegment, 2047u);
}

TEST(format_record_roundtrip) {
  uint8_t b[kRecordSize];
  LogRecord in = sample(), out;
  packRecord(in, b);
  CHECK(unpackRecord(b, out) == Unpack::Ok);
  CHECK_EQ(out.seq, in.seq);
  CHECK_EQ(out.utc, in.utc);
  CHECK_EQ(out.uptimeS, in.uptimeS);
  CHECK_EQ(out.bootId, in.bootId);
  CHECK_EQ(out.flags, in.flags);
  CHECK_EQ(out.timeTrust(), 2);
  CHECK_EQ(out.source, in.source);
  CHECK(std::memcmp(out.data, in.data, 6) == 0);
  CHECK_EQ((int32_t)getU32(out.data), 12650);
}

TEST(format_every_bit_flip_is_detected) {
  uint8_t good[kRecordSize];
  packRecord(sample(), good);
  for (size_t byte = 0; byte < kRecordSize; ++byte) {
    for (int bit = 0; bit < 8; ++bit) {
      uint8_t b[kRecordSize];
      std::memcpy(b, good, sizeof(b));
      b[byte] ^= (uint8_t)(1u << bit);
      LogRecord r;
      Unpack u = unpackRecord(b, r);
      CHECK(u != Unpack::Ok);
      if (byte < 2) CHECK(u == Unpack::BadMagic);
      else CHECK(u == Unpack::BadCrc);
    }
  }
}

TEST(format_flags_are_covered_by_crc) {
  uint8_t b[kRecordSize];
  packRecord(sample(), b);
  b[18] |= LF_SENT;  // trying to mark "sent" in place must break the record
  LogRecord r;
  CHECK(unpackRecord(b, r) == Unpack::BadCrc);
}

TEST(format_unknown_record_version_rejected) {
  LogRecord s = sample();
  s.version = 2;
  uint8_t b[kRecordSize];
  packRecord(s, b);  // valid CRC, future version
  LogRecord r;
  CHECK(unpackRecord(b, r) == Unpack::BadVersion);
}

TEST(format_segment_header_roundtrip_and_checks) {
  SegmentHeader h;
  h.epoch = 0xCAFEBABE;
  h.firstSeq = 4097;
  h.deviceId = 0x9FD9EB64;
  h.index = 17;
  uint8_t b[kHeaderSize];
  packHeader(h, b);
  CHECK(std::memcmp(b, "YSEG", 4) == 0);
  SegmentHeader r;
  CHECK(unpackHeader(b, r) == HeaderCheck::Ok);
  CHECK_EQ(r.epoch, h.epoch);
  CHECK_EQ(r.firstSeq, 4097u);
  CHECK_EQ(r.deviceId, h.deviceId);
  CHECK_EQ(r.index, 17u);
  for (size_t i = 0; i < 30; ++i) {
    uint8_t c[kHeaderSize];
    std::memcpy(c, b, sizeof(c));
    c[i] ^= 0x10;
    if (i < 28 || i == 28 || i == 29) CHECK(unpackHeader(c, r) != HeaderCheck::Ok);
  }
  h.version = 2;
  packHeader(h, b);
  CHECK(unpackHeader(b, r) == HeaderCheck::NewerVersion);
}
