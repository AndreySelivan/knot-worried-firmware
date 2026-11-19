#pragma once
// Bilge water sensor with two electrodes (FIRMWARE_ARCHITECTURE.md section 7, decision D69).
// Chain: A - 10 kOhm - N - Rw (water) - 1 kOhm - B; N is read by the ADC through 1 kOhm.
// Each cycle drives A/B in both polarities for equal times, then leaves both pins floating:
// no DC through the water on average, no current between cycles. Portable.
#include <stddef.h>
#include <stdint.h>

namespace ysens {

constexpr int32_t kWaterRTopOhm = 10000;  // A -> N
constexpr int32_t kWaterRBotOhm = 1000;   // electrode 2 -> B
constexpr int32_t kWaterVddMv = 3300;
constexpr int32_t kWaterFaultMv = kWaterVddMv * 15 / 100;  // |V1 + V2 - Vdd| above this: leak, short or open divider
constexpr uint32_t kWaterOpen = 0xFFFFFFFFu;               // electrodes open (dry)
constexpr int32_t kWaterOpenV2Uv = 20000;                  // V2 below 20 mV: treated as open

enum class Drive : uint8_t { Off, High, Low };

class WaterPins {
 public:
  virtual ~WaterPins() = default;
  virtual void drive(Drive a, Drive b) = 0;
  virtual void delayUs(uint32_t us) = 0;
  virtual int32_t senseUv(uint8_t samples) = 0;  // averaged node voltage
};

struct WaterTimings {
  uint32_t settleUs = 300;
  uint8_t samples = 8;
};

struct WaterSample {
  int32_t v1Uv = 0, v2Uv = 0;
};

// Phase 1: A high, B low. Phase 2: A low, B high. Same settle time and sample count. Then both off.
WaterSample measureWater(WaterPins& p, const WaterTimings& t = WaterTimings());

// V1 + V2 must equal Vdd for any Rw.
bool waterSampleHealthy(const WaterSample& s);
// With Vdd = V1 + V2 both phases give Rw = 10k * V1 / V2 - 1k (ohms); kWaterOpen when V2 ~ 0.
uint32_t waterResistance(const WaterSample& s);

}  // namespace ysens
