#include "sim_source.h"

#include "water.h"

#include <math.h>
#include <string.h>

namespace ysens {
namespace {

const double kTwoPi = 6.283185307179586;

int32_t wave(double t, double period, double amplitude) { return (int32_t)lround(amplitude * sin(kTwoPi * t / period)); }

int32_t voltUv(int32_t mv) { return (int32_t)((int64_t)mv * 1000 / kVoltageDivider); }
int32_t currentUv(int32_t ma) { return (int32_t)((kZeroNominalUv + kSimZeroOffsetUv + (int64_t)ma * 25 / 2) / 2); }

bool in(uint32_t t, uint32_t period, uint32_t from, uint32_t to) { return t % period >= from && t % period < to; }

}  // namespace

void simWaterPhases(uint32_t rw, int32_t& v1, int32_t& v2) {
  if (rw == kWaterOpen) {
    v1 = 3100000;  // the ADC tops out near 3.1 V at 11 dB
    v2 = 0;
    return;
  }
  int64_t vdd = (int64_t)kWaterVddMv * 1000, den = (int64_t)rw + kWaterRTopOhm + kWaterRBotOhm;
  v1 = (int32_t)(vdd * ((int64_t)rw + kWaterRBotOhm) / den);
  v2 = (int32_t)(vdd * kWaterRTopOhm / den);
}

const char* simScenarioName(uint8_t s) {
  switch (s) {
    case SIM_LONGRUN: return "longrun";
    case SIM_FAULTS: return "faults";
    default: return "normal";
  }
}

bool simScenarioFromName(const char* name, uint8_t& s) {
  for (uint8_t i = 0; i < SIM_COUNT; ++i)
    if (strcmp(name, simScenarioName(i)) == 0) {
      s = i;
      return true;
    }
  return false;
}

bool SimSource::pumpOn(uint8_t ch, uint32_t t) const {
  if (ch == 1) return in(t, 300, 100, 120);
  switch (scenario_) {
    case SIM_LONGRUN: return in(t, 900, 20, 680);  // 11 minutes
    case SIM_FAULTS: return in(t, 300, 55, 85);
    default: return in(t, 180, 20, 50);            // every 3 min for 30 s
  }
}

void SimSource::frame(uint64_t nowMs, SimFrame& f) const {
  f = SimFrame();
  double ts = (double)(nowMs - startMs_) / 1000.0;
  uint32_t t = (uint32_t)ts;
  bool p1 = pumpOn(0, t);
  for (uint8_t ch = 0; ch < kCurrentChannels; ++ch) {
    int32_t ma = pumpOn(ch, t) ? 7500 + wave(ts, 7, 1500) : wave(ts, 3, 40);  // idle: a little noise
    if (scenario_ == SIM_FAULTS && ch == 0 && in(t, 300, 60, 63)) ma = 60000;  // out of sensor range
    f.currentUv[ch] = currentUv(ma);
  }
  int32_t v1 = 12600 + wave(ts, 1800, 150) - (p1 ? 350 : 0);  // battery sags while the pump runs
  int32_t v2 = 12800 + wave(ts, 1200, 300);
  if (scenario_ == SIM_FAULTS && in(t, 300, 180, 240)) v2 = 16000;  // above the 15 V alarm
  f.voltUv[0] = voltUv(v1);
  f.voltUv[1] = voltUv(v2);
  f.voltUv[2] = voltUv(13100 + wave(ts, 900, 200));
  f.voltUv[3] = voltUv(12400 + wave(ts, 2400, 250));
  f.temps = 1;
  f.tempOk[0] = !(scenario_ == SIM_FAULTS && in(t, 300, 100, 160));  // DS18B20 drops out
  f.milliC[0] = 21000 + wave(ts, 1800, 3000);
  f.rhMilli = 60000 + wave(ts, 3600, 10000);
  f.shtMilliC = 24000 + wave(ts, 1800, 2000);
  // Water: a few minutes of salt water every 10 min; faults: a leak to ground for 20 s.
  simWaterPhases(in(t, 600, 300, 420) ? 800 : kWaterOpen, f.waterV1Uv, f.waterV2Uv);
  if (scenario_ == SIM_FAULTS && in(t, 300, 200, 220)) f.waterV1Uv = f.waterV2Uv = 50000;
}

}  // namespace ysens
