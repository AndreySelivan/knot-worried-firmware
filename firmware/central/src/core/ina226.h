#pragma once
// INA226 used as a 0-36 V voltmeter on its bus input (no shunt): 1.25 mV per step, averaging 16,
// conversion 1.1 ms, bus-only continuous mode (FIRMWARE_ARCHITECTURE.md section 7, decision D66). Portable.
#include <stdint.h>

#include "i2c_bus.h"

namespace ysens {

constexpr uint8_t kInaAddr = 0x40;
constexpr uint16_t kInaManufacturerId = 0x5449;  // "TI"
constexpr uint16_t kInaDieId = 0x2260;  // bits 15:4 = device id 0x226, bits 3:0 = die revision (any)
// Config: reserved bit 14 | AVG 16 (010) | VBUSCT 1.1 ms (100) | VSHCT 1.1 ms (100) | mode 110 (bus, continuous).
constexpr uint16_t kInaConfig = 0x4000 | (2u << 9) | (4u << 6) | (4u << 3) | 6u;  // 0x4526
constexpr int32_t kInaBusLsbUv = 1250;

class Ina226 {
 public:
  Ina226(I2cBus& bus, uint8_t addr = kInaAddr) : bus_(bus), addr_(addr) {}
  // ACK, manufacturer and die id match, configuration written and read back.
  bool begin();
  bool readBusUv(int32_t& uv);

 private:
  bool readReg(uint8_t reg, uint16_t& v);
  bool writeReg(uint8_t reg, uint16_t v);
  I2cBus& bus_;
  uint8_t addr_;
};

}  // namespace ysens
