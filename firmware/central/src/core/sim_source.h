#pragma once
// Simulation scenarios (FIRMWARE_ARCHITECTURE.md section 7): what the sensors would deliver,
// as raw ADC microvolts for voltage and current (so conversion and calibration run as on real
// hardware) and physical values for temperature and humidity. Deterministic in time. Portable.
#include <stddef.h>
#include <stdint.h>

#include "sensor_config.h"

namespace ysens {

enum SimScenario : uint8_t { SIM_NORMAL = 0, SIM_LONGRUN = 1, SIM_FAULTS = 2, SIM_COUNT = 3 };
const char* simScenarioName(uint8_t s);
bool simScenarioFromName(const char* name, uint8_t& s);

constexpr int32_t kSimZeroOffsetUv = 2500;  // simulated sensor offset (+0.4 A, below the 0.6 A off threshold): zero calibration has work to do

struct SimFrame {
  bool adsVolt = true, adsCurrent = true, sht = true;
  uint8_t temps = 1;
  bool tempOk[kMaxTemps] = {};
  int32_t voltUv[kVoltChannels] = {};
  int32_t currentUv[kCurrentChannels] = {};
  int32_t milliC[kMaxTemps] = {};
  int32_t rhMilli = 0, shtMilliC = 0;
  int32_t waterV1Uv = 0, waterV2Uv = 0;  // what the water sensor's two phases would read
};

// The two phase voltages for water resistance rw (kWaterOpen = dry), as the ADC would see them.
void simWaterPhases(uint32_t rwOhm, int32_t& v1Uv, int32_t& v2Uv);

class SimSource {
 public:
  void start(uint8_t scenario, uint64_t nowMs) {
    scenario_ = scenario < SIM_COUNT ? scenario : (uint8_t)SIM_NORMAL;
    startMs_ = nowMs;
  }
  uint8_t scenario() const { return scenario_; }
  void frame(uint64_t nowMs, SimFrame& f) const;
  // Pump state the scenario intends (for tests).
  bool pumpOn(uint8_t ch, uint32_t t) const;

 private:
  uint8_t scenario_ = SIM_NORMAL;
  uint64_t startMs_ = 0;
};

}  // namespace ysens
