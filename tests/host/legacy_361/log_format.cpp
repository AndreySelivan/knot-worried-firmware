#include "log_format.h"

#include <string.h>

#include "log_types.h"

namespace ylog {

uint16_t crc16(const uint8_t* d, size_t n) {
  uint16_t crc = 0xFFFF;
  while (n--) {
    crc ^= (uint16_t)(*d++) << 8;
    for (int i = 0; i < 8; ++i) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

uint8_t LogRecord::timeTrust() const { return (uint8_t)((flags & LF_TRUST_MASK) >> LF_TRUST_SHIFT); }

void packRecord(const LogRecord& r, uint8_t o[kRecordSize]) {
  putU16(o + 0, kRecordMagic);
  o[2] = r.version;
  o[3] = r.type;
  putU32(o + 4, r.seq);
  putU32(o + 8, r.utc);
  putU32(o + 12, r.uptimeS);
  putU16(o + 16, r.bootId);
  o[18] = r.flags;
  o[19] = r.severity;
  putU32(o + 20, r.source);
  memcpy(o + 24, r.data, 6);
  putU16(o + 30, crc16(o, 30));
}

Unpack unpackRecord(const uint8_t in[kRecordSize], LogRecord& r) {
  if (getU16(in) != kRecordMagic) return Unpack::BadMagic;
  if (getU16(in + 30) != crc16(in, 30)) return Unpack::BadCrc;
  if (in[2] != kRecordVersion) return Unpack::BadVersion;  // only version 1 exists
  r.version = in[2];
  r.type = in[3];
  r.seq = getU32(in + 4);
  r.utc = getU32(in + 8);
  r.uptimeS = getU32(in + 12);
  r.bootId = getU16(in + 16);
  r.flags = in[18];
  r.severity = in[19];
  r.source = getU32(in + 20);
  memcpy(r.data, in + 24, 6);
  return Unpack::Ok;
}

void packHeader(const SegmentHeader& h, uint8_t o[kHeaderSize]) {
  memset(o, 0, kHeaderSize);
  memcpy(o, "YSEG", 4);
  o[4] = h.version;
  putU32(o + 8, h.epoch);
  putU32(o + 12, h.firstSeq);
  putU32(o + 16, h.deviceId);
  putU32(o + 20, h.index);
  putU16(o + 28, crc16(o, 28));
}

HeaderCheck unpackHeader(const uint8_t in[kHeaderSize], SegmentHeader& h) {
  if (memcmp(in, "YSEG", 4) != 0 || getU16(in + 28) != crc16(in, 28)) return HeaderCheck::Invalid;
  h.version = in[4];
  h.epoch = getU32(in + 8);
  h.firstSeq = getU32(in + 12);
  h.deviceId = getU32(in + 16);
  h.index = getU32(in + 20);
  if (h.version > kSegmentVersion) return HeaderCheck::NewerVersion;
  if (h.version == 0) return HeaderCheck::Invalid;
  return HeaderCheck::Ok;
}

}  // namespace ylog
