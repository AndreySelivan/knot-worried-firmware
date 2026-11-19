#pragma once
// SHT31 / SHT4x humidity and temperature sensors (optional, in the board enclosure).
// SHT31 answers "read status" (0xF32D), SHT4x answers "read serial" (0x89). Portable.
#include <stddef.h>
#include <stdint.h>

#include "i2c_bus.h"

namespace ysens {

enum class ShtKind : uint8_t { None, Sht3x, Sht4x };

uint8_t shtCrc8(const uint8_t* d, size_t n);  // poly 0x31, init 0xFF
// Raw words to milli-units. SHT3x and SHT4x share the temperature formula.
int32_t shtTempMilliC(uint16_t raw);
int32_t sht3xRhMilli(uint16_t raw);
int32_t sht4xRhMilli(uint16_t raw);  // clipped to 0..100 %

class Sht {
 public:
  explicit Sht(I2cBus& bus) : bus_(bus) {}
  ShtKind detect();  // tries 0x44, then 0x45
  ShtKind kind() const { return kind_; }
  uint8_t address() const { return addr_; }
  bool measure(int32_t& tempMilliC, int32_t& rhMilli);

 private:
  bool readWords(uint8_t n, uint16_t* out);  // n words of 2 bytes + CRC
  I2cBus& bus_;
  ShtKind kind_ = ShtKind::None;
  uint8_t addr_ = 0x44;
};

}  // namespace ysens
