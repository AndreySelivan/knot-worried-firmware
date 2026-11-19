#include "ads1115.h"

namespace ysens {

uint16_t adsConfig(uint8_t channel, AdsPga pga, AdsRate rate) {
  return (uint16_t)(0x8000u                                   // OS: start a single conversion
                    | ((uint16_t)(0x4u | (channel & 3u)) << 12)  // MUX: AINx vs GND
                    | ((uint16_t)pga << 9)                    // PGA
                    | 0x0100u                                 // MODE: single-shot
                    | ((uint16_t)rate << 5)                   // DR
                    | 0x0003u);                               // COMP_QUE: comparator disabled
}

int32_t adsFullScaleUv(AdsPga pga) {
  static const int32_t kFsr[] = {6144000, 4096000, 2048000, 1024000, 512000, 256000};
  return kFsr[(uint8_t)pga <= 5 ? (uint8_t)pga : 2];
}

int32_t adsRawToUv(int16_t raw, AdsPga pga) { return (int32_t)((int64_t)raw * adsFullScaleUv(pga) / 32768); }

uint32_t adsConversionMs(AdsRate rate) {
  static const uint16_t kSps[] = {8, 16, 32, 64, 128, 250, 475, 860};
  uint16_t sps = kSps[(uint8_t)rate & 7];
  return (1000u + sps - 1) / sps + 1;  // datasheet: data rate is accurate to ±10 %
}

bool Ads1115::readReg(uint8_t reg, uint16_t& v) {
  uint8_t b[2];
  if (!bus_.write(addr_, &reg, 1) || !bus_.read(addr_, b, 2)) return false;
  v = (uint16_t)(b[0] << 8 | b[1]);
  return true;
}

bool Ads1115::writeReg(uint8_t reg, uint16_t v) {
  uint8_t b[3] = {reg, (uint8_t)(v >> 8), (uint8_t)v};
  return bus_.write(addr_, b, 3);
}

bool Ads1115::probe() {
  uint16_t cfg;
  return bus_.probe(addr_) && readReg(1, cfg);
}

bool Ads1115::readUv(uint8_t channel, AdsPga pga, AdsRate rate, int32_t& uv) {
  if (!writeReg(1, adsConfig(channel, pga, rate))) return false;
  bus_.delayMs(adsConversionMs(rate));
  uint16_t cfg = 0;
  for (int i = 0; i < 3; ++i) {  // OS reads 1 when the conversion is done
    if (!readReg(1, cfg)) return false;
    if (cfg & 0x8000u) break;
    bus_.delayMs(1);
  }
  if (!(cfg & 0x8000u)) return false;
  uint16_t raw;
  if (!readReg(0, raw)) return false;
  uv = adsRawToUv((int16_t)raw, pga);
  return true;
}

}  // namespace ysens
