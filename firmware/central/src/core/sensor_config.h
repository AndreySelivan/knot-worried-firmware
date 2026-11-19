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
enum class CurrentSource : uint8_t { None, Ads, InternalAdc };
constexpr int32_t kAdsDividerLimitMv = 69000;  // 3.3 V at the ADC input x 21
constexpr int32_t kInaLimitMv = 36000;         // INA226 bus input
constexpr int32_t kCurrentLimitMa = 50000;     // HSTS016L

struct SensorConfig {
  static constexpr uint8_t kVersion = 4;    // v4: same layout as v3, new recording defaults (D100)
  static constexpr size_t kPackedSize = 154;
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

  // Alarm thresholds of all channels from the nominal system voltage: 0.9 and 1.25 x V_nom.
  void applyNominal(uint8_t volts);
  bool voltOn(uint8_t ch) const { return ch == 0 || (ch < kVoltChannels && (voltEnabled >> ch) & 1); }
  bool currentOn(uint8_t ch) const { return ch < currentChannels; }

  void pack(uint8_t out[kPackedSize]) const;
  // v1..v4; false: unknown version, bad size or invalid values. Before v4 the old defaults
  // (step 0.1 V, gap 10 s) become the new ones (0.2 V, 60 s); values changed by the owner stay.
  bool unpack(const uint8_t* in, size_t len);
  // nullptr if fine, otherwise a short English reason.
  const char* validate() const;
};

// Conversions (integer maths, 64-bit intermediates).
int32_t calibratedMv(int64_t terminalUv, const VoltChannel& c);  // V = terminal x gain + offset
// I = |2 x node - zero| / 12.5 mV/A; node = voltage after the 1:2 divider (ADS1115 or built-in ADC).
int32_t currentMa(int32_t nodeUv, int32_t zeroUv);
// Calibration results; false if the result is implausible.
bool zeroFromSamples(const int32_t* adcUv, size_t n, int32_t& zeroUv);
// terminalUv: the channel's reading before calibration (divider: adc x 21; INA226: bus voltage).
bool gainFromReference(int64_t terminalUv, int32_t referenceMv, int16_t offsetMv, int32_t& gainPpm);  // 0.8..1.2

}  // namespace ysens
