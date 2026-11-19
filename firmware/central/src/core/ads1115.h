#pragma once
// ADS1115 16-bit ADC: single-shot, single-ended conversions (FIRMWARE_ARCHITECTURE.md section 7).
// Registers: 0 conversion, 1 config. Portable.
#include <stddef.h>
#include <stdint.h>

#include "i2c_bus.h"

namespace ysens {

constexpr uint8_t kAdsVoltAddr = 0x48;     // ADS1115 #1, ADDR -> GND
constexpr uint8_t kAdsCurrentAddr = 0x49;  // ADS1115 #2, ADDR -> VDD

enum class AdsPga : uint8_t { Fsr6144 = 0, Fsr4096 = 1, Fsr2048 = 2, Fsr1024 = 3, Fsr512 = 4, Fsr256 = 5 };
enum class AdsRate : uint8_t { Sps8 = 0, Sps16, Sps32, Sps64, Sps128, Sps250, Sps475, Sps860 };

// Config word: OS=1 (start), MUX = AINch vs GND, PGA, single-shot, rate, comparator off.
uint16_t adsConfig(uint8_t channel, AdsPga pga, AdsRate rate);
int32_t adsFullScaleUv(AdsPga pga);
int32_t adsRawToUv(int16_t raw, AdsPga pga);
uint32_t adsConversionMs(AdsRate rate);  // one conversion, rounded up, with margin

class Ads1115 {
 public:
  Ads1115(I2cBus& bus, uint8_t addr) : bus_(bus), addr_(addr) {}
  bool probe();  // ACK and a readable config register
  // Starts a conversion, waits for it and returns microvolts at the input.
  bool readUv(uint8_t channel, AdsPga pga, AdsRate rate, int32_t& uv);

 private:
  bool readReg(uint8_t reg, uint16_t& v);
  bool writeReg(uint8_t reg, uint16_t v);
  I2cBus& bus_;
  uint8_t addr_;
};

}  // namespace ysens
