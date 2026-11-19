#include "water.h"

namespace ysens {

WaterSample measureWater(WaterPins& p, const WaterTimings& t) {
  WaterSample s;
  p.drive(Drive::High, Drive::Low);
  p.delayUs(t.settleUs);
  s.v1Uv = p.senseUv(t.samples);
  p.drive(Drive::Low, Drive::High);
  p.delayUs(t.settleUs);
  s.v2Uv = p.senseUv(t.samples);
  p.drive(Drive::Off, Drive::Off);
  return s;
}

bool waterSampleHealthy(const WaterSample& s) {
  int64_t sum = (int64_t)s.v1Uv + s.v2Uv - (int64_t)kWaterVddMv * 1000;
  return (sum < 0 ? -sum : sum) <= (int64_t)kWaterFaultMv * 1000;
}

uint32_t waterResistance(const WaterSample& s) {
  if (s.v2Uv < kWaterOpenV2Uv) return kWaterOpen;
  int64_t r = (int64_t)kWaterRTopOhm * (s.v1Uv < 0 ? 0 : s.v1Uv) / s.v2Uv - kWaterRBotOhm;
  if (r < 0) r = 0;
  return r >= (int64_t)kWaterOpen ? kWaterOpen - 1 : (uint32_t)r;
}

}  // namespace ysens
