#pragma once
// Sensor settings stored as one versioned blob (ym-sens/cfg, decision D56), unit conversions and
// calibration maths (FIRMWARE_ARCHITECTURE.md section 7). Portable.
#include <stddef.h>
#include <stdint.h>

namespace ysens {

constexpr uint8_t kVoltChannels = 4;
constexpr uint8_t kCurrentChannels = 2;
constexpr uint8_t kMaxTemps = 8;
constexpr size_t kNameLen = 20;  // bytes of a channel name (UTF-8), without the terminator

// Board constants (FIRMWARE_ARCHITECTURE.md section 7).
constexpr int32_t kVoltageDivider = 21;        // 200 kOhm / 10 kOhm
constexpr int32_t kZeroNominalUv = 2500000;    // HSTS016L output at 0 A
constexpr int32_t kZeroToleranceUv = 100000;   // calibration accepted within ±0.1 V of nominal

struct VoltChannel {
  int32_t gainPpm = 1000000;  // 1.000000
  int16_t offsetMv = 0;
  uint16_t lowMv = 10800;     // alarm thresholds
  uint16_t highMv = 15000;
};

// Where a channel's reading comes from (FIRMWARE_ARCHITECTURE.md section 7, decision D66).
enum class VoltSource : uint8_t { None, AdsDivider, Ina226 };
enum class CurrentSource : uint8_t { None, Ads, InternalAdc, Ina226Shunt };
// What reads pump 1 (D106): the HSTS016L clamp (ADS1115 #2, else the built-in ADC; default, as up to 3.5.10)
// or the shunt of the INA226 module that also gives V1 (pump wired through IN+ / IN-).
constexpr uint8_t kCurSrcHsts = 0, kCurSrcIna = 1;
constexpr int32_t kInaZeroMaxNv = 500000;  // INA226 zero accepted within +-0.5 mV across the shunt
constexpr int32_t kAdsDividerLimitMv = 69000;  // 3.3 V at the ADC input x 21
constexpr int32_t kInaLimitMv = 36000;         // INA226 bus input
constexpr int32_t kCurrentLimitMa = 50000;     // HSTS016L

struct SensorConfig {
  static constexpr uint8_t kVersion = 5;    // v5: pump 1 current source and INA226 shunt (D106)
  static constexpr size_t kPackedSize = 168;
  static constexpr size_t kPackedSizeV3 = 154;  // v3 and v4
  static constexpr size_t kPackedSizeV1 = 136;
  static constexpr size_t kPackedSizeV2 = 140;

  uint8_t voltEnabled = 0x01;  // bit n = channel n+1; bit 0 (V1) is always on
  uint8_t nominalV = 12;       // 12, 24, 36 or 48
  uint8_t currentChannels = 1; // 1..2
  VoltChannel volt[kVoltChannels];
  int32_t zeroUv[kCurrentChannels] = {kZeroNominalUv, kZeroNominalUv};
  uint16_t pumpOnMa = 1000, pumpOffMa = 600, pumpOnMs = 1000, pumpOffMs = 2000, pumpLongMin = 10;
  // Thresholds while channel 1 is read by the built-in ADC (coarser, noisier); same defaults (D76).
  uint16_t pumpOnMaInt = 1000, pumpOffMaInt = 600;
  // Bilge water sensor (D69).
  uint8_t waterOn = 1;
  uint8_t waterPeriodS = 1;            // 1..10
  uint32_t waterWetOhm = 50000;        // below: wet
  uint32_t waterDryOhm = 80000;        // above: dry
  uint16_t waterOnDelayS = 10, waterOffDelayS = 30;
  int16_t tempLowC10 = -100, tempHighC10 = 600;  // 0.1 C
  // Recording of values (D100): a new record after a change of at least one step, at most one per gapS per channel.
  uint16_t stepMv = 200, stepMc = 500, gapS = 60;
  char names[kVoltChannels - 1][kNameLen + 1] = {};  // V2..V4
  // Pump 1 current from the INA226 shunt (D106). I = (V_shunt - zero) / R x gain, shown as a magnitude;
  // inaInvert flips the sign of the signed value (diagnostics: terminals reversed).
  uint8_t current1Src = kCurSrcHsts;
  uint8_t inaInvert = 0;
  uint32_t shuntUohm = 10000;  // 10 mOhm
  int32_t inaZeroNv = 0;
  int32_t inaGainPpm = 1000000;
  // Not in the v5 block (D109): the main pump is INA226 #2. Set from ChannelConfig::main by mirrorToV5; the v5
  // block then says "HSTS016L", so 3.5.11 / 3.5.12 after a rollback use clamp 1 as pump 1.
  uint8_t mainIna2 = 0;

  // Alarm thresholds of all channels from the nominal system voltage: 0.9 and 1.25 x V_nom.
  void applyNominal(uint8_t volts);
  bool voltOn(uint8_t ch) const { return ch == 0 || (ch < kVoltChannels && (voltEnabled >> ch) & 1); }
  bool currentOn(uint8_t ch) const { return ch < currentChannels; }
  bool inaCurrent() const { return current1Src == kCurSrcIna; }

  void pack(uint8_t out[kPackedSize]) const;
  // v1..v5; false: unknown version, bad size or invalid values. Before v5 pump 1 is read by the HSTS016L.
  // Before v4 the old defaults
  // (step 0.1 V, gap 10 s) become the new ones (0.2 V, 60 s); values changed by the owner stay.
  bool unpack(const uint8_t* in, size_t len);
  // nullptr if fine, otherwise a short English reason.
  const char* validate() const;
};

// ---------- channels (D108, 3.5.12) ----------
// Voltage slots: journal source SRC_VOLT + slot. 0..3 = V1..V4 as before (V1 = INA226 #1 when found and the system
// is below 48 V, else divider 1); 4..7 = INA226 #1..#4 bus voltage when it is not V1; 8 = divider 1 when it is not V1.
constexpr uint8_t kVoltSlots = 9;
constexpr uint8_t kVsInaFirst = 4;  // INA226 #n: slot kVsInaFirst + n - 1
constexpr uint8_t kVsDiv1 = 8;
// Current slots: journal source SRC_CURRENT + slot. 0 = I1 (the pump 1 current source: clamp 1 or INA226 #1 shunt),
// 1 = clamp 2 (I2), 2 = clamp 1 when it is not I1, 3..6 = INA226 #1..#4 shunt when it is not I1.
constexpr uint8_t kCurrentSlots = 7;
constexpr uint8_t kCsClamp1 = 2;
constexpr uint8_t kCsInaFirst = 3;  // INA226 #n: slot kCsInaFirst + n - 1
constexpr uint8_t kInaCount = 2;    // 3.5.12: INA226 #1 (0x40) and #2 (0x41); up to 4 in 3.5.13
constexpr uint8_t kVoltExtra = kVoltSlots - kVoltChannels;

// Shunt of an INA226 current channel (INA226 #1 keeps its fields in SensorConfig, D106).
struct InaCal {
  uint32_t shuntUohm = 10000;  // 10 mOhm
  int32_t zeroNv = 0;
  int32_t gainPpm = 1000000;
  uint8_t invert = 0;
};

struct PumpCfg {
  uint8_t pump = 0;  // "this is a pump": PUMP_ON / PUMP_OFF / PUMP_LONG_RUN with the channel's journal source
  uint16_t onMa = 1000, offMa = 600;
  uint16_t onMs = 1000, offMs = 2000;  // delays (3.5.13, D109; before: common, v5 pumpOnMs / pumpOffMs)
};

// Current channels with their own pump flag and thresholds.
enum CurId : uint8_t { CUR_INA1, CUR_INA2, CUR_CLAMP1, CUR_CLAMP2, kCurIds };
// The main pump (D109): current slot 0, journal 0x21, heartbeat "current_a" / "pump", day summary pump 1.
// INA226 #1 shunt, INA226 #2 shunt or clamp 1; clamp 2 is always pump 2 (0x22).
inline CurId mainCur(const SensorConfig& c) {
  return c.mainIna2 ? CUR_INA2 : c.inaCurrent() ? CUR_INA1 : CUR_CLAMP1;
}
inline bool mainCandidate(uint8_t id) { return id == CUR_INA1 || id == CUR_INA2 || id == CUR_CLAMP1; }
constexpr uint8_t kTempSlots = 8;

// New channel settings next to the v5 block (ym-sens/ch). The v5 block stays the source of everything it holds
// (V1..V4, clamps, INA226 #1, delays) and is still written, so going back to 3.5.11 keeps those settings.
struct ChannelConfig {
  static constexpr uint8_t kVersion = 1;
  static constexpr size_t kPackedSize = 89;
  // Optional channels (off by default: an unconnected input would only write "sensor missing" or 0 V).
  static constexpr uint8_t kDiv1 = 1;    // divider 1 also when INA226 #1 gives V1 (slot 8)
  static constexpr uint8_t kClamp1 = 2;  // clamp 1 also when the INA226 #1 shunt is pump 1 (slot 2)
  static constexpr uint8_t kIna1I = 4;   // INA226 #1 shunt also when the clamp is pump 1 (slot 3)
  static constexpr uint8_t kIna2I = 8;   // INA226 #2 shunt (slot 4)
  static constexpr uint8_t kExtraMask = 15;

  uint8_t extra = 0;
  InaCal ina2;
  VoltChannel volt[kVoltExtra];  // slots 4..8
  PumpCfg pump[kCurIds];
  uint16_t v5OnMa = 1000, v5OffMa = 600;  // SensorConfig pump thresholds when this block was written

  // ---- 3.5.13 (D109): block ym-sens/ch2. The two blocks above stay and are still written, so 3.5.12 and 3.5.11
  // after a rollback keep their settings; what they do not know is kept here for the way back. ----
  static constexpr uint8_t kVersion2 = 1;
  static constexpr size_t kPacked2Size = 73;
  uint8_t main = CUR_CLAMP1;       // main pump: CUR_INA1, CUR_INA2 or CUR_CLAMP1
  uint8_t v5Src = kCurSrcHsts;     // v5 current1Src when written: another value = older firmware chose pump 1
  uint8_t ina1V = 1;               // INA226 #1 bus voltage is V1 when found (0: V1 from divider 1)
  uint8_t ina2V = 1;               // INA226 #2 bus voltage read when found
  int32_t clampGainPpm[2] = {1000000, 1000000};  // HSTS016L clamp 1, clamp 2
  uint8_t tempOwn = 0;             // bit n: T(n+1) has its own limits, else the common ones (v5 tempLow / High)
  int16_t tLowC10[kTempSlots] = {-100, -100, -100, -100, -100, -100, -100, -100};
  int16_t tHighC10[kTempSlots] = {600, 600, 600, 600, 600, 600, 600, 600};
  static constexpr uint8_t kShtTemp = 1, kShtRh = 2;
  uint8_t shtAlarm = 0;            // SHT31 limits on (bits); off = no alarm, as before
  int16_t shtLowC10 = 0, shtHighC10 = 500;
  uint8_t rhLow = 20, rhHigh = 80;  // %RH
  uint16_t v5OnMs = 1000, v5OffMs = 2000;  // v5 pump delays when written

  int16_t tempLow(uint8_t i, const SensorConfig& c) const { return i < kTempSlots && (tempOwn >> i & 1) ? tLowC10[i] : c.tempLowC10; }
  int16_t tempHigh(uint8_t i, const SensorConfig& c) const { return i < kTempSlots && (tempOwn >> i & 1) ? tHighC10[i] : c.tempHighC10; }
  // First start of 3.5.13 (no ch2 block): as the channels were in 3.5.12.
  void init2FromV5(const SensorConfig& c);
  // The main pump keeps its pump flag, or becomes the first flagged of INA226 #1, INA226 #2, clamp 1 (switched on
  // first, D109 addendum); with none
  // flagged it stays (slot 0 is read, the old summary shows no pump). True: changed.
  bool fixMain();
  void pack2(uint8_t out[kPacked2Size]) const;
  bool unpack2(const uint8_t* in, size_t len);  // keeps the 3.5.12 fields; false: unknown version / bad values

  // First start of 3.5.12 (no block yet): the pumps as in 3.5.11 (clamp 1, clamp 2 and the INA226 #1 shunt are
  // pumps with the v5 thresholds; INA226 #2 is not), voltage thresholds from the system voltage.
  static ChannelConfig fromV5(const SensorConfig& c);
  void applyNominal(uint8_t volts);
  // The v5 pump thresholds (or delays) differ from v5OnMa / v5OffMa (v5OnMs / v5OffMs): changed by older firmware
  // (after a rollback) or through the old API fields; pump 1 and clamp 2 take them, as in 3.5.11. The v5 pump 1
  // source differs from v5Src: older firmware chose it, it becomes the main pump. True: changed.
  bool syncFromV5(const SensorConfig& c);
  // Main pump into the v5 block (3.5.11 reads them there): source, thresholds, delays; plus mainIna2.
  void mirrorToV5(SensorConfig& c) const;
  CurId pump1(const SensorConfig& c) const { return mainCur(c); }
  bool inaCurrentOn(uint8_t n, const SensorConfig& c) const {  // n = 1, 2: the shunt of INA226 #n is read
    return n == 1 ? mainCur(c) == CUR_INA1 || (extra & kIna1I) : n == 2 && (mainCur(c) == CUR_INA2 || (extra & kIna2I));
  }
  bool clamp1On(const SensorConfig& c) const { return mainCur(c) == CUR_CLAMP1 || (extra & kClamp1); }
  InaCal inaCal(uint8_t n, const SensorConfig& c) const;
  const VoltChannel& voltOf(uint8_t slot, const SensorConfig& c) const {
    return slot < kVoltChannels ? c.volt[slot] : volt[slot < kVoltSlots ? slot - kVoltChannels : 0];
  }

  void pack(uint8_t out[kPackedSize]) const;
  bool unpack(const uint8_t* in, size_t len);  // false: unknown version, bad size or invalid values
  const char* validate(const SensorConfig& c) const;  // nullptr if fine
};

// Which current channel a current slot reads now (kCurIds: none) and the slot of a channel.
CurId curOfSlot(uint8_t slot, const SensorConfig& c);
uint8_t slotOfCur(CurId id, const SensorConfig& c);

// Conversions (integer maths, 64-bit intermediates).
int32_t calibratedMv(int64_t terminalUv, const VoltChannel& c);  // V = terminal x gain + offset
// I = |2 x node - zero| / 12.5 mV/A; node = voltage after the 1:2 divider (ADS1115 or built-in ADC).
int32_t currentMa(int32_t nodeUv, int32_t zeroUv);
// INA226 shunt (D106): limit = 81.92 mV / R; signed current in mA (before the invert setting).
int32_t inaLimitMa(uint32_t shuntUohm);
int32_t shuntMa(int32_t shuntNv, int32_t zeroNv, uint32_t shuntUohm, int32_t gainPpm);
bool shuntZeroFromSamples(const int32_t* shuntNv, size_t n, int32_t& zeroNv);  // within +-0.5 mV
// rawMa: magnitude with gain 1; at least 100 mA. Result 0.8..1.2.
bool currentGainFromReference(int32_t rawMa, int32_t referenceMa, int32_t& gainPpm);
// Calibration results; false if the result is implausible.
bool zeroFromSamples(const int32_t* adcUv, size_t n, int32_t& zeroUv);
// terminalUv: the channel's reading before calibration (divider: adc x 21; INA226: bus voltage).
bool gainFromReference(int64_t terminalUv, int32_t referenceMv, int16_t offsetMv, int32_t& gainPpm);  // 0.8..1.2

}  // namespace ysens
