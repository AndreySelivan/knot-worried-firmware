#include "sensor_config.h"

#include <string.h>

#include "ina226.h"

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
  w.p = out + kPackedSizeV3;  // v5 fields
  w.u8(current1Src); w.u8(inaInvert);
  w.u32(shuntUohm); w.u32((uint32_t)inaZeroNv); w.u32((uint32_t)inaGainPpm);
}

bool SensorConfig::unpack(const uint8_t* in, size_t len) {
  bool v1 = in[0] == 1 && len == kPackedSizeV1;
  bool v2 = in[0] == 2 && len == kPackedSizeV2;
  bool v34 = (in[0] == 3 || in[0] == 4) && len == kPackedSizeV3;
  bool v5 = in[0] == kVersion && len == kPackedSize;
  if (!v1 && !v2 && !v34 && !v5) return false;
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
  if (v5) {
    r.p = in + kPackedSizeV3;
    c.current1Src = r.u8();
    c.inaInvert = r.u8();
    c.shuntUohm = r.u32();
    c.inaZeroNv = (int32_t)r.u32();
    c.inaGainPpm = (int32_t)r.u32();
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
  if (current1Src > kCurSrcIna || inaInvert > 1) return "pump 1 current source must be HSTS016L or INA226";
  if (shuntUohm < 100 || shuntUohm > 1000000) return "INA226 shunt must be 0.1..1000 mOhm";
  if (inaZeroNv < -kInaZeroMaxNv || inaZeroNv > kInaZeroMaxNv) return "INA226 current zero out of range";
  if (inaGainPpm < 800000 || inaGainPpm > 1200000) return "INA226 current gain must be 0.8..1.2";
  if (inaCurrent() && nominalV == 48) return "INA226 current needs a system voltage of 36 V or less";
  if (inaCurrent() && pumpOnMa >= inaLimitMa(shuntUohm)) return "pump on threshold must be below the INA226 shunt limit";
  return nullptr;
}

// ---------- ChannelConfig (D108) ----------

namespace {
void packVolt(Writer& w, const VoltChannel& c) {
  w.u32((uint32_t)c.gainPpm);
  w.u16((uint16_t)c.offsetMv);
  w.u16(c.lowMv);
  w.u16(c.highMv);
}
void unpackVolt(Reader& r, VoltChannel& c) {
  c.gainPpm = (int32_t)r.u32();
  c.offsetMv = (int16_t)r.u16();
  c.lowMv = r.u16();
  c.highMv = r.u16();
}
const char* voltProblem(const VoltChannel& c) {
  if (c.gainPpm < 800000 || c.gainPpm > 1200000) return "voltage gain must be 0.8..1.2";
  if (c.offsetMv < -2000 || c.offsetMv > 2000) return "voltage offset must be within +-2000 mV";
  if (c.lowMv >= c.highMv) return "voltage low threshold must be below high";
  return nullptr;
}
}  // namespace

ChannelConfig ChannelConfig::fromV5(const SensorConfig& c) {
  ChannelConfig n;
  n.applyNominal(c.nominalV);
  for (PumpCfg& p : n.pump) {
    p.onMa = c.pumpOnMa;
    p.offMa = c.pumpOffMa;
  }
  n.pump[CUR_INA1].pump = n.pump[CUR_CLAMP1].pump = n.pump[CUR_CLAMP2].pump = 1;
  n.v5OnMa = c.pumpOnMa;
  n.v5OffMa = c.pumpOffMa;
  n.init2FromV5(c);
  return n;
}

void ChannelConfig::init2FromV5(const SensorConfig& c) {
  ChannelConfig d;  // defaults of the 3.5.13 fields
  main = c.inaCurrent() ? CUR_INA1 : CUR_CLAMP1;
  v5Src = c.current1Src;
  ina1V = ina2V = 1;
  clampGainPpm[0] = clampGainPpm[1] = 1000000;
  tempOwn = 0;
  for (uint8_t i = 0; i < kTempSlots; ++i) {
    tLowC10[i] = c.tempLowC10;
    tHighC10[i] = c.tempHighC10;
  }
  shtAlarm = 0;
  shtLowC10 = d.shtLowC10;
  shtHighC10 = d.shtHighC10;
  rhLow = d.rhLow;
  rhHigh = d.rhHigh;
  for (PumpCfg& p : pump) {
    p.onMs = c.pumpOnMs;
    p.offMs = c.pumpOffMs;
  }
  v5OnMs = c.pumpOnMs;
  v5OffMs = c.pumpOffMs;
}

bool ChannelConfig::fixMain() {
  if (mainCandidate(main) && pump[main].pump) return false;
  // First a marked channel that is switched on (a pump on this boat), then any marked one.
  const CurId order[3] = {CUR_INA1, CUR_INA2, CUR_CLAMP1};
  const uint8_t onBit[3] = {kIna1I, kIna2I, kClamp1};
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = 0; i < 3; ++i) {
      if (pump[order[i]].pump && (pass || (extra & onBit[i]))) {
        main = order[i];
        return true;
      }
    }
  }
  if (mainCandidate(main)) return false;
  main = CUR_CLAMP1;
  return true;
}

void ChannelConfig::applyNominal(uint8_t volts) {
  for (VoltChannel& c : volt) {
    c.lowMv = (uint16_t)(volts * 900);
    c.highMv = (uint16_t)(volts * 1250);
  }
}

bool ChannelConfig::syncFromV5(const SensorConfig& c) {
  bool changed = false;
  if (c.current1Src != v5Src) {  // pump 1 source chosen by older firmware or the old API field
    main = c.inaCurrent() ? CUR_INA1 : CUR_CLAMP1;
    v5Src = c.current1Src;
    changed = true;
  }
  const CurId ids[2] = {(CurId)main, CUR_CLAMP2};
  if (c.pumpOnMa != v5OnMa || c.pumpOffMa != v5OffMa) {
    for (CurId id : ids) {
      pump[id].onMa = c.pumpOnMa;
      pump[id].offMa = c.pumpOffMa;
    }
    v5OnMa = c.pumpOnMa;
    v5OffMa = c.pumpOffMa;
    changed = true;
  }
  if (c.pumpOnMs != v5OnMs || c.pumpOffMs != v5OffMs) {
    for (CurId id : ids) {
      pump[id].onMs = c.pumpOnMs;
      pump[id].offMs = c.pumpOffMs;
    }
    v5OnMs = c.pumpOnMs;
    v5OffMs = c.pumpOffMs;
    changed = true;
  }
  return changed;
}

void ChannelConfig::mirrorToV5(SensorConfig& c) const {
  CurId m = mainCandidate(main) ? (CurId)main : CUR_CLAMP1;
  c.current1Src = m == CUR_INA1 ? kCurSrcIna : kCurSrcHsts;
  c.mainIna2 = m == CUR_INA2;
  const PumpCfg& p = pump[m];
  c.pumpOnMa = p.onMa;
  c.pumpOffMa = p.offMa;
  c.pumpOnMs = p.onMs;
  c.pumpOffMs = p.offMs;
}

void ChannelConfig::pack2(uint8_t out[kPacked2Size]) const {
  memset(out, 0, kPacked2Size);
  Writer w{out};
  w.u8(kVersion2);
  w.u8(main); w.u8(v5Src); w.u8(ina1V); w.u8(ina2V);
  for (int32_t g : clampGainPpm) w.u32((uint32_t)g);
  w.u8(tempOwn);
  for (uint8_t i = 0; i < kTempSlots; ++i) {
    w.u16((uint16_t)tLowC10[i]);
    w.u16((uint16_t)tHighC10[i]);
  }
  w.u8(shtAlarm); w.u16((uint16_t)shtLowC10); w.u16((uint16_t)shtHighC10); w.u8(rhLow); w.u8(rhHigh);
  w.u16(v5OnMs); w.u16(v5OffMs);
  for (const PumpCfg& p : pump) {
    w.u16(p.onMs);
    w.u16(p.offMs);
  }
}

namespace {
const char* part2Problem(const ChannelConfig& c) {
  if (!mainCandidate(c.main)) return "main pump must be ina1.i, ina2.i or clamp1.i";
  if (c.v5Src > kCurSrcIna || c.ina1V > 1 || c.ina2V > 1) return "invalid channel switch";
  for (int32_t g : c.clampGainPpm)
    if (g < 800000 || g > 1200000) return "clamp current gain must be 0.8..1.2";
  for (uint8_t i = 0; i < kTempSlots; ++i)
    if ((c.tempOwn >> i & 1) && (c.tLowC10[i] >= c.tHighC10[i] || c.tLowC10[i] < -550 || c.tHighC10[i] > 1250))
      return "temperature limits invalid (low below high, -55..125 C)";
  if (c.shtAlarm > 3) return "invalid humidity sensor alarm switch";
  if (c.shtLowC10 >= c.shtHighC10 || c.shtLowC10 < -400 || c.shtHighC10 > 1250) return "SHT31 temperature limits invalid (low below high, -40..125 C)";
  if (c.rhLow >= c.rhHigh || c.rhHigh > 100) return "humidity limits invalid (low below high, 0..100 %)";
  for (const PumpCfg& p : c.pump)
    if (p.onMs < 100 || p.onMs > 10000 || p.offMs < 100 || p.offMs > 10000) return "pump delays must be 0.1..10 s";
  return nullptr;
}
}  // namespace

bool ChannelConfig::unpack2(const uint8_t* in, size_t len) {
  if (len != kPacked2Size || in[0] != kVersion2) return false;
  ChannelConfig c = *this;
  Reader r{in + 1};
  c.main = r.u8(); c.v5Src = r.u8(); c.ina1V = r.u8(); c.ina2V = r.u8();
  for (int32_t& g : c.clampGainPpm) g = (int32_t)r.u32();
  c.tempOwn = r.u8();
  for (uint8_t i = 0; i < kTempSlots; ++i) {
    c.tLowC10[i] = (int16_t)r.u16();
    c.tHighC10[i] = (int16_t)r.u16();
  }
  c.shtAlarm = r.u8(); c.shtLowC10 = (int16_t)r.u16(); c.shtHighC10 = (int16_t)r.u16(); c.rhLow = r.u8(); c.rhHigh = r.u8();
  c.v5OnMs = r.u16(); c.v5OffMs = r.u16();
  for (PumpCfg& p : c.pump) {
    p.onMs = r.u16();
    p.offMs = r.u16();
  }
  if (part2Problem(c)) return false;
  *this = c;
  return true;
}

InaCal ChannelConfig::inaCal(uint8_t n, const SensorConfig& c) const {
  if (n != 1) return ina2;
  InaCal k;
  k.shuntUohm = c.shuntUohm;
  k.zeroNv = c.inaZeroNv;
  k.gainPpm = c.inaGainPpm;
  k.invert = c.inaInvert;
  return k;
}

void ChannelConfig::pack(uint8_t out[kPackedSize]) const {
  memset(out, 0, kPackedSize);
  Writer w{out};
  w.u8(kVersion);
  w.u8(extra);
  w.u32(ina2.shuntUohm); w.u32((uint32_t)ina2.zeroNv); w.u32((uint32_t)ina2.gainPpm); w.u8(ina2.invert);
  for (const VoltChannel& v : volt) packVolt(w, v);
  for (const PumpCfg& p : pump) {
    w.u8(p.pump);
    w.u16(p.onMa);
    w.u16(p.offMa);
  }
  w.u16(v5OnMa);
  w.u16(v5OffMa);
}

bool ChannelConfig::unpack(const uint8_t* in, size_t len) {
  if (len != kPackedSize || in[0] != kVersion) return false;
  ChannelConfig c;
  Reader r{in + 1};
  c.extra = r.u8();
  c.ina2.shuntUohm = r.u32(); c.ina2.zeroNv = (int32_t)r.u32(); c.ina2.gainPpm = (int32_t)r.u32(); c.ina2.invert = r.u8();
  for (VoltChannel& v : c.volt) unpackVolt(r, v);
  for (PumpCfg& p : c.pump) {
    p.pump = r.u8();
    p.onMa = r.u16();
    p.offMa = r.u16();
  }
  c.v5OnMa = r.u16();
  c.v5OffMa = r.u16();
  if (c.extra > kExtraMask || c.ina2.invert > 1 || c.ina2.shuntUohm < 100 || c.ina2.shuntUohm > 1000000) return false;
  for (const VoltChannel& v : c.volt)
    if (voltProblem(v)) return false;
  for (const PumpCfg& p : c.pump)
    if (p.pump > 1 || p.offMa >= p.onMa || p.onMa > 50000) return false;
  *this = c;
  return true;
}

const char* ChannelConfig::validate(const SensorConfig& c) const {
  if (extra > kExtraMask) return "unknown optional channel";
  for (const VoltChannel& v : volt)
    if (const char* why = voltProblem(v)) return why;
  if (ina2.shuntUohm < 100 || ina2.shuntUohm > 1000000) return "INA226 #2 shunt must be 0.1..1000 mOhm";
  if (ina2.zeroNv < -kInaZeroMaxNv || ina2.zeroNv > kInaZeroMaxNv) return "INA226 #2 current zero out of range";
  if (ina2.gainPpm < 800000 || ina2.gainPpm > 1200000) return "INA226 #2 current gain must be 0.8..1.2";
  if (ina2.invert > 1) return "INA226 #2 invert must be 0 or 1";
  for (uint8_t i = 0; i < kCurIds; ++i) {
    const PumpCfg& p = pump[i];
    if (p.pump > 1) return "pump flag must be 0 or 1";
    if (p.offMa >= p.onMa || p.onMa > 50000) return "pump off threshold must be below on threshold (max 50 A)";
    uint8_t n = i == CUR_INA1 ? 1 : i == CUR_INA2 ? 2 : 0;
    if (n && p.pump && inaCurrentOn(n, c) && p.onMa >= inaLimitMa(inaCal(n, c).shuntUohm)) {
      return n == 1 ? "INA226 #1 current: pump on threshold must be below the shunt limit"
                    : "INA226 #2 current: pump on threshold must be below the shunt limit";
    }
  }
  if (c.nominalV == 48 && (extra & (kIna1I | kIna2I) || main == CUR_INA1 || main == CUR_INA2))
    return "INA226 current needs a system voltage of 36 V or less";
  return part2Problem(*this);
}

// Slot 0 = the main pump; the other candidates keep their own slots (D108, D109).
CurId curOfSlot(uint8_t slot, const SensorConfig& c) {
  CurId m = mainCur(c);
  switch (slot) {
    case 0: return m;
    case 1: return CUR_CLAMP2;
    case kCsClamp1: return m == CUR_CLAMP1 ? kCurIds : CUR_CLAMP1;
    case kCsInaFirst: return m == CUR_INA1 ? kCurIds : CUR_INA1;
    case kCsInaFirst + 1: return m == CUR_INA2 ? kCurIds : CUR_INA2;
    default: return kCurIds;
  }
}

uint8_t slotOfCur(CurId id, const SensorConfig& c) {
  if (id == CUR_CLAMP2) return 1;
  if (id == mainCur(c)) return 0;
  return id == CUR_INA1 ? kCsInaFirst : id == CUR_INA2 ? kCsInaFirst + 1 : kCsClamp1;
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

int32_t inaLimitMa(uint32_t shuntUohm) { return shuntUohm ? (int32_t)(kInaShuntFullNv / shuntUohm) : 0; }  // nV / uOhm = mA

int32_t shuntMa(int32_t shuntNv, int32_t zeroNv, uint32_t shuntUohm, int32_t gainPpm) {
  if (!shuntUohm) return 0;
  return (int32_t)(((int64_t)shuntNv - zeroNv) * gainPpm / 1000000 / (int64_t)shuntUohm);
}

bool shuntZeroFromSamples(const int32_t* shuntNv, size_t n, int32_t& zeroNv) {
  if (!n) return false;
  int64_t sum = 0;
  for (size_t i = 0; i < n; ++i) sum += shuntNv[i];
  int64_t z = sum / (int64_t)n;
  if (z < -kInaZeroMaxNv || z > kInaZeroMaxNv) return false;
  zeroNv = (int32_t)z;
  return true;
}

bool currentGainFromReference(int32_t rawMa, int32_t referenceMa, int32_t& gainPpm) {
  if (rawMa < 100 || referenceMa <= 0) return false;  // below 0.1 A the shunt reading is mostly noise
  int64_t g = (int64_t)referenceMa * 1000000 / rawMa;
  if (g < 800000 || g > 1200000) return false;
  gainPpm = (int32_t)g;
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
