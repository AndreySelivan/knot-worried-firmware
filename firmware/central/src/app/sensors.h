#pragma once
// t_sens: sensors on the board (ADS1115 x2, DS18B20, SHT, INA226, water) or, in prototype builds, the simulation, through
// core/sensor_engine (FIRMWARE_ARCHITECTURE.md section 7). Others read snapshots and send requests.
#include <Arduino.h>

#include "../app_config.h"

#include "../core/daily_summary.h"
#include "../core/sensor_config.h"
#include "../core/sensor_engine.h"

namespace sensors {

struct Snapshot {
#if YM_PROTOTYPE
  bool sim;
  uint8_t scenario;
#endif
  ysens::Presence adsVolt, adsCurrent, sht, ina;
  ysens::VoltSource voltSource[ysens::kVoltChannels];
  ysens::CurrentSource currentSource[ysens::kCurrentChannels];
  int32_t nodeUv[ysens::kCurrentChannels];  // last voltage after the 1:2 divider
  uint8_t temps;    // DS18B20 found
  ysens::Presence tempPresence[ysens::kMaxTemps];
  ysens::Reading volt[ysens::kVoltChannels], amps[ysens::kCurrentChannels], temp[ysens::kMaxTemps], rh, enclosure;
  bool pumpRunning[ysens::kCurrentChannels];
  uint32_t pumpRunS[ysens::kCurrentChannels];
  int32_t pumpPeakMa[ysens::kCurrentChannels];
  bool alarm[ysens::kVoltChannels + ysens::kMaxTemps];  // V1..V4, T1..T8
  bool noVolt[ysens::kVoltChannels];                    // below 1 V
  ysens::WaterView water;
  bool waterFitted;  // pins configured
  ysum::DayRecord today;
  ysens::SensorConfig cfg;
};

enum class CmdType : uint8_t {
  SetConfig,
  Zero,
  VoltCal,
  SaveDay,
  LogCleared,  // the log was cleared: next values are written as first ones (D100)
#if YM_PROTOTYPE
  SimOn,
  SimOff,
#endif
};

bool begin();  // in setup(): settings, queue; hardware probing happens in the task
void taskFn(void*);
Snapshot snapshot();
// Runs a command in t_sens and waits for its one-line English result. True = done.
bool request(CmdType t, String& reply, uint8_t a = 0, int32_t v = 0, const ysens::SensorConfig* cfg = nullptr,
             uint32_t timeoutMs = 5000);
// Before a planned restart: current day summary to NVS, marked complete.
void saveDayForRestart();
// Prototype serial commands: sensors, sim, zero, vcal, profile, summary, curmon.
bool handleCommand(const String& line, Print& out);

}  // namespace sensors
