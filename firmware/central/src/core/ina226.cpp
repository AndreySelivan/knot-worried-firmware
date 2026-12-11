#include "ina226.h"

namespace ysens {

bool Ina226::readReg(uint8_t reg, uint16_t& v) {
  uint8_t b[2];
  if (!bus_.write(addr_, &reg, 1) || !bus_.read(addr_, b, 2)) return false;
  v = (uint16_t)(b[0] << 8 | b[1]);
  return true;
}

bool Ina226::writeReg(uint8_t reg, uint16_t v) {
  uint8_t b[3] = {reg, (uint8_t)(v >> 8), (uint8_t)v};
  return bus_.write(addr_, b, 3);
}

bool Ina226::begin() {
  uint16_t man = 0, die = 0, cfg = 0;
  if (!bus_.probe(addr_) || !readReg(0xFE, man) || !readReg(0xFF, die)) return false;
  if (man != kInaManufacturerId || (die & 0xFFF0) != kInaDieId) return false;  // revision may differ (0x2261 seen)
  return writeReg(0x00, kInaConfig) && readReg(0x00, cfg) && cfg == kInaConfig;
}

bool Ina226::readBusUv(int32_t& uv) {
  uint16_t raw;
  if (!readReg(0x02, raw)) return false;
  if (raw & 0x8000) return false;  // bus register is always positive; bit 15 set = garbage
  uv = (int32_t)raw * kInaBusLsbUv;
  return true;
}

bool Ina226::readShuntNv(int32_t& nv, bool& saturated) {
  uint16_t raw;
  if (!readReg(0x01, raw)) return false;
  int16_t v = (int16_t)raw;
  saturated = v == INT16_MAX || v == INT16_MIN;
  nv = (int32_t)v * kInaShuntLsbNv;
  return true;
}

}  // namespace ysens
