#include "sensor_config.h"

#include <stdio.h>
#include <string.h>

#include "channels.h"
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
  n.pump[CUR_INA1].pump = n.pump[CUR_CLAMP1].pump = n.pump[CUR_CLAMP2].pump = 1;  // = kPrioDefault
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

void ChannelConfig::pumpsFromPrio() {
  for (uint8_t k = 0; k < kCurIds; ++k) pump[k].pump = prioOn(chanOfCur(k)) ? 1 : 0;
  shtAlarm = (uint8_t)((prioOn(CH_SHT_T) ? kShtTemp : 0) | (prioOn(CH_SHT_H) ? kShtRh : 0));
}

void ChannelConfig::prioFromPumps() {
  for (uint8_t k = 0; k < kCurIds; ++k) {
    uint32_t b = chBit(chanOfCur(k));
    prio = pump[k].pump ? prio | b : prio & ~b;
  }
}

uint8_t ChannelConfig::pumpMask() const {
  uint8_t m = 0;
  for (uint8_t k = 0; k < kCurIdsV1; ++k)
    if (pump[k].pump) m |= (uint8_t)(1u << k);
  return m;
}

void ChannelConfig::pack3(uint8_t out[kPacked3Size]) const {
  memset(out, 0, kPacked3Size);
  Writer w{out};
  w.u8(kVersion3);
  w.u32(prio); w.u32(hide); w.u32(hasLo); w.u32(hasHi);
  for (const CurNorm& n : cur) {
    w.u32((uint32_t)n.loMa);
    w.u32((uint32_t)n.hiMa);
  }
  const InaCal* const inaOut[2] = {&ina3, &ina4};
  for (const InaCal* k : inaOut) {
    w.u32(k->shuntUohm); w.u32((uint32_t)k->zeroNv); w.u32((uint32_t)k->gainPpm); w.u8(k->invert);
  }
  w.u8(ina3V); w.u8(ina4V); w.u8(extra3);
  for (uint8_t k = kCurIdsV1; k < kCurIds; ++k) {
    w.u16(pump[k].onMa); w.u16(pump[k].offMa); w.u16(pump[k].onMs); w.u16(pump[k].offMs);
  }
  // Mirrors as written now: the pump flags and shtAlarm follow Priority (pumpsFromPrio before every save).
  w.u8(pumpMask());
  w.u8(shtAlarm);
  w.u8(main);                                                   // the real main pump (ch2 gets clamp 1 for #3 / #4)
  w.u8(mainCandidateV1(main) ? main : (uint8_t)CUR_CLAMP1);    // what ch2 holds for it
}

bool ChannelConfig::unpack3(const uint8_t* in, size_t len) {
  if (len != kPacked3Size || in[0] != kVersion3) return false;
  ChannelConfig c = *this;
  Reader r{in + 1};
  c.prio = r.u32() & kChanAll; c.hide = r.u32() & kChanAll; c.hasLo = r.u32() & kChanNumeric; c.hasHi = r.u32() & kChanNumeric;
  for (CurNorm& n : c.cur) {
    n.loMa = (int32_t)r.u32();
    n.hiMa = (int32_t)r.u32();
  }
  InaCal* const inaIn[2] = {&c.ina3, &c.ina4};
  for (InaCal* k : inaIn) {
    k->shuntUohm = r.u32(); k->zeroNv = (int32_t)r.u32(); k->gainPpm = (int32_t)r.u32(); k->invert = r.u8();
  }
  c.ina3V = r.u8(); c.ina4V = r.u8(); c.extra3 = r.u8();
  for (uint8_t k = kCurIdsV1; k < kCurIds; ++k) {
    PumpCfg& p = c.pump[k];
    p.onMa = r.u16(); p.offMa = r.u16(); p.onMs = r.u16(); p.offMs = r.u16();
    p.pump = c.prioOn(chanOfCur(k)) ? 1 : 0;
  }
  c.pumpCopy = r.u8();
  c.shtCopy = r.u8();
  uint8_t main3 = r.u8(), main2 = r.u8();
  if (c.ina3V > 1 || c.ina4V > 1 || c.extra3 > kExtra3Mask || main3 >= kCurIds || !mainCandidate(main3)) return false;
  if (c.ina3.invert > 1 || c.ina4.invert > 1 || !c.ina3.shuntUohm || !c.ina4.shuntUohm) return false;
  if (c.main == main2) c.main = main3;  // ch2 unchanged since 3.6.0 wrote it: the real main (maybe INA226 #3 / #4)
  c.mainCopy = main3;
  *this = c;
  return true;
}

bool ChannelConfig::takeOldMirrors() {
  bool changed = false;
  if (pumpMask() != pumpCopy) {  // 3.5.x changed a pump flag: Priority of the four old current channels follows
    for (uint8_t k = 0; k < kCurIdsV1; ++k) {
      uint32_t b = chBit(chanOfCur(k));
      prio = pump[k].pump ? prio | b : prio & ~b;
    }
    changed = true;
  }
  if (shtAlarm != shtCopy) {
    prio = (shtAlarm & kShtTemp) ? prio | chBit(CH_SHT_T) : prio & ~chBit(CH_SHT_T);
    prio = (shtAlarm & kShtRh) ? prio | chBit(CH_SHT_H) : prio & ~chBit(CH_SHT_H);
    changed = true;
  }
  pumpCopy = pumpMask();
  shtCopy = shtAlarm;
  return changed;
}

void ChannelConfig::initPrio(const SensorConfig& c, uint8_t romMask) {
  prio = 0;
  prioFromPumps();
  auto set = [&](uint8_t id, bool on) {
    if (on) prio |= chBit(id);
  };
  set(CH_INA1_V, ina1V);
  set(CH_INA2_V, ina2V);
  set(CH_INA3_V, ina3V);
  set(CH_INA4_V, ina4V);
  set(CH_DIV1_V, true);  // V1 when INA226 #1 is not, or the optional divider 1: always read with alarms
  for (uint8_t ch = 1; ch < kVoltChannels; ++ch) set(CH_DIV1_V + ch, c.voltOn(ch));
  for (uint8_t i = 0; i < kTempSlots; ++i) set(CH_T1 + i, romMask >> i & 1);
  set(CH_SHT_T, shtAlarm & kShtTemp);
  set(CH_SHT_H, shtAlarm & kShtRh);
  set(CH_W1, c.waterOn);
  hide = 0;
  hasLo = hasHi = kChanNumeric;
  for (CurNorm& n : cur) n = CurNorm();
}

bool ChannelConfig::fixMain() {
  if (mainCandidate(main) && pump[main].pump) return false;
  // First a marked channel that is switched on (a pump on this boat), then any marked one.
  const CurId order[5] = {CUR_INA1, CUR_INA2, CUR_INA3, CUR_INA4, CUR_CLAMP1};
  const bool on[5] = {(extra & kIna1I) != 0, (extra & kIna2I) != 0, (extra3 & kIna3I) != 0, (extra3 & kIna4I) != 0,
                      (extra & kClamp1) != 0};
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = 0; i < 5; ++i) {
      if (pump[order[i]].pump && (pass || on[i])) {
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
  uint8_t n = inaOfCur(m);
  c.mainInaN = n >= 2 ? n : 0;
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
  w.u8(mainCandidateV1(main) ? main : (uint8_t)CUR_CLAMP1);  // 3.5.13+ refuse the block with INA226 #3 / #4
  w.u8(v5Src); w.u8(ina1V); w.u8(ina2V);
  for (int32_t g : clampGainPpm) w.u32((uint32_t)g);
  w.u8(tempOwn);
  for (uint8_t i = 0; i < kTempSlots; ++i) {
    w.u16((uint16_t)tLowC10[i]);
    w.u16((uint16_t)tHighC10[i]);
  }
  w.u8(shtAlarm); w.u16((uint16_t)shtLowC10); w.u16((uint16_t)shtHighC10); w.u8(rhLow); w.u8(rhHigh);
  w.u16(v5OnMs); w.u16(v5OffMs);
  for (uint8_t k = 0; k < kCurIdsV1; ++k) {
    w.u16(pump[k].onMs);
    w.u16(pump[k].offMs);
  }
}

namespace {
const char* part2Problem(const ChannelConfig& c) {
  if (!mainCandidate(c.main)) return "main pump must be ina1.i .. ina4.i or clamp1.i";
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
  for (uint8_t k = 0; k < kCurIdsV1; ++k) {
    c.pump[k].onMs = r.u16();
    c.pump[k].offMs = r.u16();
  }
  if (part2Problem(c)) return false;
  *this = c;
  return true;
}

const char* ChannelConfig::normProblem() const {
  static char why[64];
  for (uint8_t id = 0; id < kChanCount; ++id) {
    uint32_t b = chBit(id);
    if ((kChanNumeric & b) && (prio & b) && !(hasLo & b) && !(hasHi & b)) {
      snprintf(why, sizeof(why), "%s: Priority needs a normal range (low, high or both)", chanName((ChanId)id));
      return why;
    }
  }
  for (uint8_t k = 0; k < kCurIds; ++k) {
    uint32_t b = chBit(chanOfCur(k));
    bool lo = hasLo & b, hi = hasHi & b;
    if ((lo && (cur[k].loMa < 0 || cur[k].loMa > 100000)) || (hi && (cur[k].hiMa < 0 || cur[k].hiMa > 100000)))
      return "current normal range must be 0..100 A";
    if (lo && hi && cur[k].loMa >= cur[k].hiMa) return "current normal range: low must be below high";
  }
  return nullptr;
}

void ChannelConfig::setInaCal(uint8_t n, SensorConfig& c, const InaCal& k) {
  if (n == 2) ina2 = k;
  else if (n == 3) ina3 = k;
  else if (n == 4) ina4 = k;
  else if (n == 1) {
    c.shuntUohm = k.shuntUohm;
    c.inaZeroNv = k.zeroNv;
    c.inaGainPpm = k.gainPpm;
    c.inaInvert = k.invert;
  }
}

void ChannelConfig::setInaCurrentOn(uint8_t n, bool on) {
  auto bit = [on](uint8_t& f, uint8_t m) { f = on ? (uint8_t)(f | m) : (uint8_t)(f & ~m); };
  if (n == 1) bit(extra, kIna1I);
  else if (n == 2) bit(extra, kIna2I);
  else if (n == 3) bit(extra3, kIna3I);
  else if (n == 4) bit(extra3, kIna4I);
}

void ChannelConfig::setInaVoltOn(uint8_t n, bool on) {
  (n == 1 ? ina1V : n == 2 ? ina2V : n == 3 ? ina3V : ina4V) = on ? 1 : 0;
}

InaCal ChannelConfig::inaCal(uint8_t n, const SensorConfig& c) const {
  if (n == 3) return ina3;
  if (n == 4) return ina4;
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
  for (uint8_t k = 0; k < kCurIdsV1; ++k) {
    w.u8(pump[k].pump);
    w.u16(pump[k].onMa);
    w.u16(pump[k].offMa);
  }
  w.u16(v5OnMa);
  w.u16(v5OffMa);
}

bool ChannelConfig::unpack(const uint8_t* in, size_t len) {
  if (len != kPackedSize || in[0] != kVersion) return false;
  ChannelConfig c = *this;  // keeps the 3.5.13 and 3.6.0 fields
  Reader r{in + 1};
  c.extra = r.u8();
  c.ina2.shuntUohm = r.u32(); c.ina2.zeroNv = (int32_t)r.u32(); c.ina2.gainPpm = (int32_t)r.u32(); c.ina2.invert = r.u8();
  for (VoltChannel& v : c.volt) unpackVolt(r, v);
  for (uint8_t k = 0; k < kCurIdsV1; ++k) {
    PumpCfg& p = c.pump[k];
    p.pump = r.u8();
    p.onMa = r.u16();
    p.offMa = r.u16();
  }
  for (uint8_t k = kCurIdsV1; k < kCurIds; ++k) c.pump[k] = pump[k];  // INA226 #3 / #4: ym-sens/ch3
  c.v5OnMa = r.u16();
  c.v5OffMa = r.u16();
  if (c.extra > kExtraMask || c.ina2.invert > 1 || c.ina2.shuntUohm < 100 || c.ina2.shuntUohm > 1000000) return false;
  for (const VoltChannel& v : c.volt)
    if (voltProblem(v)) return false;
  for (uint8_t k = 0; k < kCurIdsV1; ++k)
    if (c.pump[k].pump > 1 || c.pump[k].offMa >= c.pump[k].onMa || c.pump[k].onMa > 50000) return false;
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
  const InaCal* more[2] = {&ina3, &ina4};
  for (int i = 0; i < 2; ++i) {
    static const char* const kShunt[2] = {"INA226 #3 shunt must be 0.1..1000 mOhm", "INA226 #4 shunt must be 0.1..1000 mOhm"};
    static const char* const kZero[2] = {"INA226 #3 current zero out of range", "INA226 #4 current zero out of range"};
    static const char* const kGain[2] = {"INA226 #3 current gain must be 0.8..1.2", "INA226 #4 current gain must be 0.8..1.2"};
    const InaCal& k = *more[i];
    if (k.shuntUohm < 100 || k.shuntUohm > 1000000) return kShunt[i];
    if (k.zeroNv < -kInaZeroMaxNv || k.zeroNv > kInaZeroMaxNv) return kZero[i];
    if (k.gainPpm < 800000 || k.gainPpm > 1200000) return kGain[i];
    if (k.invert > 1) return "INA226 invert must be 0 or 1";
  }
  if (extra3 > kExtra3Mask || ina3V > 1 || ina4V > 1) return "unknown optional channel";
  for (uint8_t i = 0; i < kCurIds; ++i) {
    const PumpCfg& p = pump[i];
    if (p.pump > 1) return "pump flag must be 0 or 1";
    if (p.offMa >= p.onMa || p.onMa > 50000) return "pump off threshold must be below on threshold (max 50 A)";
    uint8_t n = inaOfCur(i);
    if (n && p.pump && inaCurrentOn(n, c) && p.onMa >= inaLimitMa(inaCal(n, c).shuntUohm)) {
      static const char* const kWhy[4] = {"INA226 #1 current: pump on threshold must be below the shunt limit",
                                          "INA226 #2 current: pump on threshold must be below the shunt limit",
                                          "INA226 #3 current: pump on threshold must be below the shunt limit",
                                          "INA226 #4 current: pump on threshold must be below the shunt limit"};
      return kWhy[n - 1];
    }
  }
  bool inaI = (extra & (kIna1I | kIna2I)) || extra3 || inaOfCur(main);
  if (c.nominalV == 48 && inaI) return "INA226 current needs a system voltage of 36 V or less";
  if (const char* why = normProblem()) return why;
  return part2Problem(*this);
}

// Slot 0 = the main pump; the other candidates keep their own slots (D108, D109).
CurId curOfSlot(uint8_t slot, const SensorConfig& c) {
  CurId m = mainCur(c);
  CurId k;
  if (slot == 0) return m;
  if (slot == 1) return CUR_CLAMP2;
  if (slot == kCsClamp1) k = CUR_CLAMP1;
  else if (slot >= kCsInaFirst && slot < kCsInaFirst + kInaCount) k = curOfIna((uint8_t)(slot - kCsInaFirst + 1));
  else return kCurIds;
  return k == m ? kCurIds : k;
}

uint8_t slotOfCur(CurId id, const SensorConfig& c) {
  if (id == CUR_CLAMP2) return 1;
  if (id == mainCur(c)) return 0;
  uint8_t n = inaOfCur(id);
  return n ? (uint8_t)(kCsInaFirst + n - 1) : kCsClamp1;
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

namespace ysens {

ChannelLoad loadChannels(const SensorConfig& conf, const uint8_t* ch, size_t chLen, const uint8_t* ch2, size_t ch2Len,
                         const uint8_t* ch3, size_t ch3Len, uint8_t romMask, ChannelConfig& c) {
  ChannelLoad r;
  uint8_t note = 0;
  auto say = [&](const char* m) {
    if (note < 4) r.notes[note++] = m;
  };
  c = ChannelConfig();
  bool have = ch && c.unpack(ch, chLen);
  if (ch && !have) say("WARNING: stored channel settings unreadable; channels as in 3.5.11");
  if (!have) {
    c = ChannelConfig::fromV5(conf);
    r.dirty = true;
  }
  if (have && (!ch2 || !c.unpack2(ch2, ch2Len))) {  // first start of 3.5.13: as the channels were in 3.5.12
    c.init2FromV5(conf);
    r.dirty = true;
  }
  if (have && ch3 && c.unpack3(ch3, ch3Len)) {
    if (c.takeOldMirrors()) {
      say("pump marks or SHT alarms changed by older firmware: Priority follows them");
      r.dirty = true;
    }
  } else {
    c.initPrio(conf, romMask);
    say("first start of the 3.6.0 settings: Priority from the pump marks and alarms of 3.5.x");
    r.dirty = true;
  }
  if (c.syncFromV5(conf)) r.dirty = true;  // pump 1 source, thresholds or delays changed by older firmware
  if (c.fixMain()) r.dirty = true;
  if (c.validate(conf)) {  // e.g. 48 V set by older firmware while an INA226 current was on
    c.extra &= (uint8_t)~(ChannelConfig::kIna1I | ChannelConfig::kIna2I);
    c.extra3 = 0;
    if (conf.nominalV == 48 && inaOfCur((CurId)c.main) > 1) c.main = CUR_CLAMP1;
    if (c.normProblem()) {  // a norm without bounds: the old thresholds on both sides again
      c.hasLo = c.hasHi = kChanNumeric;
      for (CurNorm& n : c.cur) n = CurNorm();
    }
    if (c.validate(conf)) {
      say("WARNING: channel settings invalid; channels as in 3.5.11");
      c = ChannelConfig::fromV5(conf);
      c.initPrio(conf, romMask);
    }
    r.dirty = true;
  }
  c.pumpsFromPrio();
  c.pumpCopy = c.pumpMask();
  c.shtCopy = c.shtAlarm;
  return r;
}

}  // namespace ysens
