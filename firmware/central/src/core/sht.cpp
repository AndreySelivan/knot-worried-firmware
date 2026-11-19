#include "sht.h"

namespace ysens {

uint8_t shtCrc8(const uint8_t* d, size_t n) {
  uint8_t c = 0xFF;
  for (size_t i = 0; i < n; ++i) {
    c ^= d[i];
    for (int b = 0; b < 8; ++b) c = (uint8_t)((c & 0x80) ? (c << 1) ^ 0x31 : c << 1);
  }
  return c;
}

int32_t shtTempMilliC(uint16_t raw) { return -45000 + (int32_t)((int64_t)175000 * raw / 65535); }
int32_t sht3xRhMilli(uint16_t raw) { return (int32_t)((int64_t)100000 * raw / 65535); }
int32_t sht4xRhMilli(uint16_t raw) {
  int32_t v = -6000 + (int32_t)((int64_t)125000 * raw / 65535);
  return v < 0 ? 0 : v > 100000 ? 100000 : v;
}

bool Sht::readWords(uint8_t n, uint16_t* out) {
  uint8_t b[6];
  if (n > 2 || !bus_.read(addr_, b, (size_t)n * 3)) return false;
  for (uint8_t i = 0; i < n; ++i) {
    if (shtCrc8(b + i * 3, 2) != b[i * 3 + 2]) return false;
    out[i] = (uint16_t)(b[i * 3] << 8 | b[i * 3 + 1]);
  }
  return true;
}

ShtKind Sht::detect() {
  kind_ = ShtKind::None;
  static const uint8_t kAddrs[] = {0x44, 0x45};
  for (uint8_t a : kAddrs) {
    if (!bus_.probe(a)) continue;
    addr_ = a;
    uint16_t w[2];
    const uint8_t status[2] = {0xF3, 0x2D};
    if (bus_.write(a, status, 2) && readWords(1, w)) return kind_ = ShtKind::Sht3x;
    const uint8_t serial = 0x89;
    if (bus_.write(a, &serial, 1)) {
      bus_.delayMs(1);
      if (readWords(2, w)) return kind_ = ShtKind::Sht4x;
    }
  }
  return kind_;
}

bool Sht::measure(int32_t& tempMilliC, int32_t& rhMilli) {
  if (kind_ == ShtKind::None) return false;
  if (kind_ == ShtKind::Sht3x) {
    const uint8_t cmd[2] = {0x24, 0x00};  // single shot, high repeatability, no clock stretching
    if (!bus_.write(addr_, cmd, 2)) return false;
    bus_.delayMs(16);
  } else {
    const uint8_t cmd = 0xFD;  // high precision
    if (!bus_.write(addr_, &cmd, 1)) return false;
    bus_.delayMs(10);
  }
  uint16_t w[2];
  if (!readWords(2, w)) return false;
  tempMilliC = shtTempMilliC(w[0]);
  rhMilli = kind_ == ShtKind::Sht3x ? sht3xRhMilli(w[1]) : sht4xRhMilli(w[1]);
  return true;
}

}  // namespace ysens
