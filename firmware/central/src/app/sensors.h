#pragma once
// t_sens: sensors on the board (ADS1115 x2, DS18B20, SHT, INA226, water) or, in prototype builds, the simulation, through
// core/sensor_engine (FIRMWARE_ARCHITECTURE.md section 7). Others read snapshots and send requests.
#include <Arduino.h>

#include "../app_config.h"

#include "../core/channels.h"
#include "../core/daily_summary.h"
#include "../core/sensor_config.h"
#include "../core/sensor_engine.h"

namespace sensors {

struct Snapshot {
#if YM_PROTOTYPE
  bool sim;
  uint8_t scenario;
#endif
  ysens::Presence adsVolt, adsCurrent, sht, ina, ina2;
  ysens::Presence inaN[ysens::kInaCount];  // INA226 #1..#4 (inaN[0] = ina, inaN[1] = ina2)
  // By voltage slot (SRC_VOLT + slot: V1..V4, INA226 #n when not V1, divider 1 when not V1) and current slot
  // (SRC_CURRENT + slot: I1, clamp 2, clamp 1 when not I1, INA226 #n shunt when not I1), D108.
  ysens::VoltSource voltSource[ysens::kVoltSlots];
  ysens::CurrentSource currentSource[ysens::kCurrentSlots];
  int32_t nodeUv[ysens::kCurrentSlots];  // last voltage after the 1:2 divider
  int32_t shuntNv[ysens::kCurrentSlots];  // INA226 source: last shunt voltage (D106)
  int32_t signedMa[ysens::kCurrentSlots]; // INA226 source: current with sign (after the invert setting)
  ysens::Presence currentPresence[ysens::kCurrentSlots];  // current sensor signal (D67 / D106)
  uint8_t temps;    // DS18B20 found
  bool tempFitted[ysens::kMaxTemps];  // T<n> found in this run (numbers pinned to the ROM, D108: there may be gaps)
  uint8_t rom[ysens::kMaxTemps][8];   // ROM pinned to T<n> (zeros: none)
  ysens::Presence tempPresence[ysens::kMaxTemps];
  ysens::Reading volt[ysens::kVoltSlots], amps[ysens::kCurrentSlots], temp[ysens::kMaxTemps], rh, enclosure;
  bool pumpRunning[ysens::kCurrentSlots];
  uint32_t pumpRunS[ysens::kCurrentSlots];
  uint16_t pumpRunsToday[ysens::kCurrentSlots];  // finished runs today (slots 0, 1: the day summary, kept over a restart)
  uint32_t pumpSecToday[ysens::kCurrentSlots];
  int32_t pumpPeakMa[ysens::kCurrentSlots];
  bool voltAlarm[ysens::kVoltSlots], tempAlarm[ysens::kMaxTemps];
  bool noVolt[ysens::kVoltSlots];  // below 1 V
  ysens::WaterView water;
  bool waterFitted;  // pins configured
  ysum::DayRecord today;
  ysens::SensorConfig cfg;
  ysens::ChannelConfig cc;
  bool v1Ina;                         // V1 is read by INA226 #1
  bool listed[ysens::kChanCount];     // channel reported to the server (configured and seen since start, D108)
  bool rangeOut[ysens::kChanCount];   // beyond the sensor's range now (D109)
  int32_t voltRawUv[ysens::kVoltSlots];  // terminal voltage before calibration (divider: adc x 21; INA226: bus)
};

// Value of a channel now (null: no reading); water: 1000 wet, 0 dry.
ysens::Reading channelValue(const Snapshot& s, ysens::ChanId id);
// Local channel names (div2.v..div4.v from the v5 block) / store them: names of V2..V4 also go to the v5 block.
void channelNames(ysens::ChannelNames& out);
bool setChannelNames(const ysens::ChannelNames& n, String& reply);
// Names (32 bytes, "" = default name of table 4.1) and words of all channels (D111); the old 20-byte names stand in
// where no new one is set.
void channelLabels(ysens::ChannelLabels& out);
// One channel's name (<= 32 bytes UTF-8, "" = default name) and words, checked by the caller; the old 20-byte name
// is written too (cut), for 3.5.x after a rollback and for the v1 description.
bool setChannelLabel(ysens::ChanId id, const char* name, const ysens::ChannelWords& words, String& reply);

enum class CmdType : uint8_t {
  SetConfig,
  Zero,
  VoltCal,
  CurrentCal,  // pump 1 on the INA226 shunt: gain from a multimeter reading in mA (D106)
  SaveDay,
  LogCleared,  // the log was cleared: next values are written as first ones (D100)
  RenumberTemps,  // forget the stored DS18B20 numbers, number the sensors found now in ROM order (D108)
  SetChannels,    // channel settings (D108): the ChannelConfig in the request
  SetBoth,        // one card of the Sensors page (D109): both blocks as edited
  Probe,          // look for missing I2C devices and DS18B20 again ("Check again", D109)
#if YM_PROTOTYPE
  SimOn,
  SimOff,
#endif
};

bool begin();  // in setup(): settings, queue; hardware probing happens in the task
void taskFn(void*);
Snapshot snapshot();
// Runs a command in t_sens and waits for its one-line English result. True = done.
// VoltCal: a = voltage slot; CurrentCal: a = current slot (D108).
bool request(CmdType t, String& reply, uint8_t a = 0, int32_t v = 0, const ysens::SensorConfig* cfg = nullptr,
             uint32_t timeoutMs = 5000);
bool requestChannels(const ysens::ChannelConfig& cc, String& reply);
bool requestSettings(const ysens::SensorConfig& cfg, const ysens::ChannelConfig& cc, String& reply);
// Before a planned restart: current day summary to NVS, marked complete.
void saveDayForRestart();
// Prototype serial commands: sensors, sim, zero, vcal, profile, summary, curmon.
bool handleCommand(const String& line, Print& out);

}  // namespace sensors
