#include "sensor_config.h"

#include <string.h>

namespace ysens {
namespace {

struct Writer {
  uint8_t* p;
  void u8(uint8_t v) { *p++ = v; }
  void u16(uint16_t v) { u8((uint8_t)v); u8((uint8_t)(v >> 8)); }
  void u32(uint32_t v) { u16((uint16_t)v); u16((uint16_t)(v >> 16)); }
  void bytes(const void* d, size_t n) { memcpy(p, d, n); p += n; }
};

struct Reader {
  const uint8_t* p;
  uint8_t u8() { return *p++; }
  uint16_t u16() { uint16_t v = (uint16_t)(p[0] | p[1] << 8); p += 2; return v; }
  uint32_t u32() { uint32_t v = u16(); return v | (uint32_t)u16() << 16; }
  void bytes(void* d, size_t n) { memcpy(d, p, n); p += n; }
};

}  // namespace

void SensorConfig::applyNominal(uint8_t volts) {
  nominalV = volts;
  for (VoltChannel& c : volt) {
    c.lowMv = (uint16_t)(volts * 900);
    c.highMv = (uint16_t)(volts * 1250);
  }
}

void SensorConfig::pack(uint8_t out[kPackedSize]) const {
  memset(out, 0, kPackedSize);
  Writer w{out};
  w.u8(kVersion);
  w.u8(voltEnabled | 1);
  w.u8(nominalV);
  w.u8(currentChannels);
  for (const VoltChannel& c : volt) {
    w.u32((uint32_t)c.gainPpm);
    w.u16((uint16_t)c.offsetMv);
    w.u16(c.lowMv);
    w.u16(c.highMv);
  }
  for (int32_t z : zeroUv) w.u32((uint32_t)z);
  w.u16(pumpOnMa); w.u16(pumpOffMa); w.u16(pumpOnMs); w.u16(pumpOffMs); w.u16(pumpLongMin);
  w.u16((uint16_t)tempLowC10); w.u16((uint16_t)tempHighC10);
  w.u16(stepMv); w.u16(stepMc); w.u16(gapS);
  for (const auto& n : names) w.bytes(n, kNameLen + 1);
  w.p = out + kPackedSizeV1;  // v2 fields after the v1 layout (byte 135 is padding)
  w.u16(pumpOnMaInt); w.u16(pumpOffMaInt);
  w.u8(waterOn); w.u8(waterPeriodS); w.u32(waterWetOhm); w.u32(waterDryOhm);
  w.u16(waterOnDelayS); w.u16(waterOffDelayS);
}

bool SensorConfig::unpack(const uint8_t* in, size_t len) {
  bool v1 = in[0] == 1 && len == kPackedSizeV1;
  bool v2 = in[0] == 2 && len == kPackedSizeV2;
  bool v3 = in[0] == 3 && len == kPackedSize;
  if (!v1 && !v2 && !v3 && (len != kPackedSize || in[0] != kVersion)) return false;
  SensorConfig c;
  Reader r{in + 1};
  c.voltEnabled = r.u8() | 1;
  c.nominalV = r.u8();
  c.currentChannels = r.u8();
  for (VoltChannel& v : c.volt) {
    v.gainPpm = (int32_t)r.u32();
    v.offsetMv = (int16_t)r.u16();
    v.lowMv = r.u16();
    v.highMv = r.u16();
  }
  for (int32_t& z : c.zeroUv) z = (int32_t)r.u32();
  c.pumpOnMa = r.u16(); c.pumpOffMa = r.u16(); c.pumpOnMs = r.u16(); c.pumpOffMs = r.u16(); c.pumpLongMin = r.u16();
  c.tempLowC10 = (int16_t)r.u16(); c.tempHighC10 = (int16_t)r.u16();
  c.stepMv = r.u16(); c.stepMc = r.u16(); c.gapS = r.u16();
  for (auto& n : c.names) {
    r.bytes(n, kNameLen + 1);
    n[kNameLen] = 0;
  }
  if (!v1) {
    r.p = in + kPackedSizeV1;
    c.pumpOnMaInt = r.u16();
    c.pumpOffMaInt = r.u16();
  }
  if (!v1 && !v2) {
    c.waterOn = r.u8();
    c.waterPeriodS = r.u8();
    c.waterWetOhm = r.u32();
    c.waterDryOhm = r.u32();
    c.waterOnDelayS = r.u16();
    c.waterOffDelayS = r.u16();
  }
  if (in[0] < 4 && c.stepMv == 100 && c.gapS == 10) {  // old defaults (D100)
    c.stepMv = 200;
    c.gapS = 60;
  }
  if (c.validate()) return false;
  *this = c;
  return true;
}

const char* SensorConfig::validate() const {
  if (nominalV != 12 && nominalV != 24 && nominalV != 36 && nominalV != 48) return "system voltage must be 12, 24, 36 or 48";
  if (currentChannels < 1 || currentChannels > kCurrentChannels) return "current channels must be 1 or 2";
  for (const VoltChannel& c : volt) {
    if (c.gainPpm < 800000 || c.gainPpm > 1200000) return "voltage gain must be 0.8..1.2";
    if (c.offsetMv < -2000 || c.offsetMv > 2000) return "voltage offset must be within +-2000 mV";
    if (c.lowMv >= c.highMv) return "voltage low threshold must be below high";
  }
  for (int32_t z : zeroUv)
    if (z < kZeroNominalUv - kZeroToleranceUv || z > kZeroNominalUv + kZeroToleranceUv) return "current zero out of range";
  if (pumpOffMa >= pumpOnMa || pumpOnMa > 50000) return "pump off threshold must be below on threshold (max 50 A)";
  if (pumpOffMaInt >= pumpOnMaInt || pumpOnMaInt > 50000)
    return "built-in ADC: pump off threshold must be below on threshold (max 50 A)";
  if (pumpOnMs < 100 || pumpOnMs > 10000 || pumpOffMs < 100 || pumpOffMs > 10000) return "pump delays must be 0.1..10 s";
  if (pumpLongMin < 1 || pumpLongMin > 1440) return "long run must be 1..1440 min";
  if (waterPeriodS < 1 || waterPeriodS > 10) return "water check period must be 1..10 s";
  if (waterWetOhm < 100 || waterWetOhm >= waterDryOhm || waterDryOhm > 10000000)
    return "water: wet threshold must be below dry threshold (100 ohm..10 Mohm)";
  if (waterOnDelayS < 1 || waterOnDelayS > 3600 || waterOffDelayS < 1 || waterOffDelayS > 3600)
    return "water delays must be 1..3600 s";
  if (tempLowC10 >= tempHighC10 || tempLowC10 < -550 || tempHighC10 > 1250) return "temperature thresholds invalid";
  if (stepMv < 10 || stepMv > 5000 || stepMc < 100 || stepMc > 10000) return "recording steps out of range";
  if (gapS < 1 || gapS > 3600) return "minimum gap must be 1..3600 s";
  return nullptr;
}

int32_t calibratedMv(int64_t terminalUv, const VoltChannel& c) {
  return (int32_t)(terminalUv * c.gainPpm / 1000000000LL) + c.offsetMv;
}

int32_t currentMa(int32_t nodeUv, int32_t zeroUv) {
  // |2 x node - zero| uV / 12.5 uV per mA: the direction of the current does not matter for the pump
  int64_t d = (int64_t)2 * nodeUv - zeroUv;
  return (int32_t)((d < 0 ? -d : d) * 2 / 25);
}

bool zeroFromSamples(const int32_t* adcUv, size_t n, int32_t& zeroUv) {
  if (!n) return false;
  int64_t sum = 0;
  for (size_t i = 0; i < n; ++i) sum += adcUv[i];
  int64_t z = 2 * sum / (int64_t)n;
  if (z < kZeroNominalUv - kZeroToleranceUv || z > kZeroNominalUv + kZeroToleranceUv) return false;
  zeroUv = (int32_t)z;
  return true;
}

bool gainFromReference(int64_t terminalUv, int32_t referenceMv, int16_t offsetMv, int32_t& gainPpm) {
  int64_t raw = terminalUv;  // uV at the terminal, gain 1
  if (raw < 1000000) return false;                  // below 1 V nothing sensible to calibrate
  int64_t g = ((int64_t)referenceMv - offsetMv) * 1000LL * 1000000LL / raw;
  if (g < 800000 || g > 1200000) return false;
  gainPpm = (int32_t)g;
  return true;
}

}  // namespace ysens
