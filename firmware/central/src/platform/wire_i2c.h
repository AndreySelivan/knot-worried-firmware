#pragma once
// The one I2C bus (GPIO 8/9): DS3231 from loopTask, sensors from t_sens. Every transaction
// runs under one mutex (I2cLock), so the two tasks never interleave on the wire.
#include <stdint.h>

#include "../core/i2c_bus.h"

namespace wire_i2c {
bool begin(int sda, int scl, uint32_t hz);  // idempotent; creates the mutex
}

// Held for one transaction. Does nothing before wire_i2c::begin().
struct I2cLock {
  I2cLock();
  ~I2cLock();
};

class WireI2c : public ysens::I2cBus {
 public:
  bool probe(uint8_t addr) override;
  bool write(uint8_t addr, const uint8_t* buf, size_t n) override;
  bool read(uint8_t addr, uint8_t* buf, size_t n) override;
  void delayMs(uint32_t ms) override;
};
