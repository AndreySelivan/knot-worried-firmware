#pragma once
// INA226: 0-36 V voltmeter on its bus input (1.25 mV per step, D66) and, since 3.5.11, the voltage across its
// shunt (IN+ / IN-, 2.5 uV per step, +-81.92 mV) for the pump current (D106). Averaging 16, conversion 1.1 ms each,
// shunt and bus continuous. The calibration and current registers (0x05 / 0x04) are not used: the current is
// shunt voltage / resistance, computed in sensor_engine with its own zero and gain. Portable.
#include <stdint.h>

#include "i2c_bus.h"

namespace ysens {

constexpr uint8_t kInaAddr = 0x40;   // INA226 #1: A1 = GND, A0 = GND
constexpr uint8_t kIna2Addr = 0x41;  // INA226 #2: A1 = GND, A0 = VS (D108)
constexpr uint8_t kIna3Addr = 0x42;  // INA226 #3: A1 = GND, A0 = SDA (D111, the former 3.5.17)
constexpr uint8_t kIna4Addr = 0x43;  // INA226 #4: A1 = GND, A0 = SCL
constexpr uint8_t kInaAddrOf[4] = {kInaAddr, kIna2Addr, kIna3Addr, kIna4Addr};
constexpr uint16_t kInaManufacturerId = 0x5449;  // "TI"
constexpr uint16_t kInaDieId = 0x2260;  // bits 15:4 = device id 0x226, bits 3:0 = die revision (any)
// Config: reserved bit 14 | AVG 16 (010) | VBUSCT 1.1 ms (100) | VSHCT 1.1 ms (100) | mode 111 (shunt and bus,
// continuous). Until 3.5.10 mode 110 (bus only): the shunt was not measured at all.
constexpr uint16_t kInaConfig = 0x4000 | (2u << 9) | (4u << 6) | (4u << 3) | 7u;  // 0x4527
constexpr int32_t kInaBusLsbUv = 1250;
constexpr int32_t kInaShuntLsbNv = 2500;
constexpr int32_t kInaShuntFullNv = 81920000;  // 32768 x 2.5 uV

class Ina226 {
 public:
  Ina226(I2cBus& bus, uint8_t addr = kInaAddr) : bus_(bus), addr_(addr) {}
  // ACK, manufacturer and die id match, configuration written and read back.
  bool begin();
  bool readBusUv(int32_t& uv);
  // Signed shunt voltage in nanovolts; saturated = register at its limit (the real voltage may be higher).
  bool readShuntNv(int32_t& nv, bool& saturated);

 private:
  bool readReg(uint8_t reg, uint16_t& v);
  bool writeReg(uint8_t reg, uint16_t v);
  I2cBus& bus_;
  uint8_t addr_;
};

}  // namespace ysens
