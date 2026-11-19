#pragma once
// Raw I2C access for the sensor drivers (ADS1115, SHT). Device: platform/wire_i2c (shared bus
// with the DS3231, every transaction under one mutex). Host tests: fake devices.
// Portable: no Arduino or ESP-IDF headers.
#include <stddef.h>
#include <stdint.h>

namespace ysens {

class I2cBus {
 public:
  virtual ~I2cBus() = default;
  virtual bool probe(uint8_t addr) = 0;                                   // device ACKs its address
  virtual bool write(uint8_t addr, const uint8_t* buf, size_t n) = 0;
  virtual bool read(uint8_t addr, uint8_t* buf, size_t n) = 0;
  virtual void delayMs(uint32_t ms) = 0;                                  // conversion waits
};

}  // namespace ysens
