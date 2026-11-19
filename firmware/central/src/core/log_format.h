#pragma once
// Binary formats of the event log (FIRMWARE_ARCHITECTURE.md section 7).
// Portable: explicit little-endian packing, no struct layout assumptions.
#include <stddef.h>
#include <stdint.h>

namespace ylog {

constexpr size_t kRecordSize = 32;
constexpr size_t kHeaderSize = 32;
constexpr size_t kSegmentBytes = 64 * 1024;
constexpr uint32_t kRecordsPerSegment = (uint32_t)((kSegmentBytes - kHeaderSize) / kRecordSize);  // 2047
constexpr uint16_t kRecordMagic = 0x4C59;  // "YL"
constexpr uint8_t kRecordVersion = 1;
constexpr uint8_t kSegmentVersion = 1;

// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, no final xor.
uint16_t crc16(const uint8_t* data, size_t len);

struct LogRecord {
  uint8_t version = kRecordVersion;
  uint8_t type = 0;
  uint32_t seq = 0;
  uint32_t utc = 0;       // 0 = unknown when written
  uint32_t uptimeS = 0;
  uint16_t bootId = 0;
  uint8_t flags = 0;
  uint8_t severity = 0;
  uint32_t source = 0;
  uint8_t data[6] = {};

  uint8_t timeTrust() const;
};

enum class Unpack : uint8_t { Ok, BadMagic, BadCrc, BadVersion };

// Layout: 0 magic u16 | 2 version | 3 type | 4 seq | 8 utc | 12 uptime_s | 16 boot_id u16 |
// 18 flags | 19 severity | 20 source | 24 data[6] | 30 crc16 over bytes 0..29 (flags included).
void packRecord(const LogRecord& r, uint8_t out[kRecordSize]);
Unpack unpackRecord(const uint8_t in[kRecordSize], LogRecord& out);

// Segment header, 32 bytes:
// 0 "YSEG" | 4 version | 5..7 reserved 0 | 8 epoch | 12 first_seq | 16 device_id |
// 20 segment_index | 24..27 reserved 0 | 28 crc16 over bytes 0..27 | 30..31 reserved 0.
struct SegmentHeader {
  uint8_t version = kSegmentVersion;
  uint32_t epoch = 0;
  uint32_t firstSeq = 0;
  uint32_t deviceId = 0;
  uint32_t index = 0;
};

enum class HeaderCheck : uint8_t { Ok, Invalid, NewerVersion };

void packHeader(const SegmentHeader& h, uint8_t out[kHeaderSize]);
HeaderCheck unpackHeader(const uint8_t in[kHeaderSize], SegmentHeader& out);

}  // namespace ylog
