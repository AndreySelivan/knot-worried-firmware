#include "wire_rtc_bus.h"

#include <Wire.h>

#include "wire_i2c.h"

bool WireRtcBus::begin() { return wire_i2c::begin(sda_, scl_, hz_); }

bool WireRtcBus::probe() {
  I2cLock l;
  Wire.beginTransmission(addr_);
  return Wire.endTransmission() == 0;
}

bool WireRtcBus::read(uint8_t reg, uint8_t* buf, size_t n) {
  I2cLock l;
  Wire.beginTransmission(addr_);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(addr_, n) != n) return false;
  for (size_t i = 0; i < n; ++i) buf[i] = (uint8_t)Wire.read();
  return true;
}

bool WireRtcBus::write(uint8_t reg, const uint8_t* buf, size_t n) {
  I2cLock l;
  Wire.beginTransmission(addr_);
  Wire.write(reg);
  Wire.write(buf, n);
  return Wire.endTransmission() == 0;
}
