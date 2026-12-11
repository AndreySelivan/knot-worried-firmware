#pragma once
// Sensor decisions without hardware (FIRMWARE_ARCHITECTURE.md sections 7-8): device presence,
// measurable range, value recording rules, pump detection, alarms and the daily accumulation.
// The board (or the simulation) feeds raw readings; events go to a sink. Portable.
#include <stddef.h>
#include <stdint.h>

#include "channels.h"
#include "daily_summary.h"
#include "kv_store.h"
#include "log_types.h"
#include "sensor_config.h"
#include "water.h"

namespace ysens {

enum class Presence : uint8_t { Unknown, Present, Missing, Lost };

// Sensor presence (D74): the log says "stopped responding" only after 30 s of continuous silence and
// "connected" only after 30 s of continuous work; the same event of the same sensor at most once per
// 10 min (a change hidden by the pause is written when it ends). Flips are counted: one SENSOR_UNSTABLE
// per hour with the count when there were at least kUnstableMinFlips.
constexpr uint32_t kLostAfterMs = 30000;
constexpr uint32_t kFoundAfterMs = 30000;
constexpr uint32_t kSameEventGapMs = 10UL * 60 * 1000;
constexpr uint32_t kUnstableWindowMs = 60UL * 60 * 1000;
constexpr uint16_t kUnstableMinFlips = 4;
constexpr uint16_t kWaterMinDebounceS = 5;  // water / dry state must hold at least this long
constexpr int32_t kHumidityStepMilli = 1000;  // humidity next to pump events only after a 1 %RH change
constexpr uint32_t kMissingEveryS = 24UL * 3600;  // temperature / humidity "not found at start": once a day

// Temperature and humidity sensors (DS18B20 T1..T8, SHT) may simply not be fitted: their "not found at start"
// is written at most once a day, across restarts (D77). The time of the last one is kept in ym-sens/m<src hex>.
bool dailyMissingDevice(uint32_t dev);
class MissingDaily {
 public:
  explicit MissingDaily(ykv::KvStore& kv) : kv_(kv) {}
  // True: write the event now (and remember utc). utc 0 = time unknown: only if never written before.
  bool allow(uint32_t dev, uint32_t utc);

 private:
  ykv::KvStore& kv_;
};
constexpr uint32_t kAlarmHoldMs = 10000;
// Normal range (D111 section 7): a channel with Priority and a norm is in norm, out of norm or not evaluated.
// Every change holds 10 s (kAlarmHoldMs); the edges are ALARM_RAISED / ALARM_CLEARED. A value missing longer than
// kNullEndMs ends the evaluation. While a channel is out of norm, a record is written at least every kAliveMs
// (life sign, guarantee G2).
constexpr uint32_t kNullEndMs = 30000;
constexpr uint32_t kAliveMs = 60000;
constexpr uint8_t kNormSlots = 27;  // voltage slots, current slots, T1..T8, SHT temperature, humidity, water
// Voltage (D78, D100): below 1 V is "no voltage". NO_VOLTAGE / VOLTAGE_BACK once on each change during work (held
// 10 s), never at start; inside the state no values are written. With Priority "no voltage" is out of norm (D111).
constexpr int32_t kNoVoltageMv = 1000;
constexpr int32_t kAdcRangeHighUv = 3300000;  // voltage ADC input must stay below its 3.3 V supply
constexpr int32_t kAdcRangeLowUv = -100000;
constexpr int32_t kCurrentRangeMa = 55000;
// HSTS016L output 1.875..3.125 V = 0.94..1.56 V after the 1:2 divider. Far outside: no sensor signal
// (not connected, no power), reported as presence of the current sensor (source SRC_CURRENT + ch), D67.
constexpr int32_t kNodeMinUv = 500000, kNodeMaxUv = 2000000;
constexpr int32_t kDebugCurrentStepMa = 500;

struct Reading {
  bool valid = false;
  int32_t value = 0;  // milli-units
};

enum class WaterState : uint8_t { Unknown, Dry, Wet };

struct WaterView {
  WaterState state = WaterState::Unknown;
  bool fault = false;      // V1 + V2 far from Vdd
  bool measured = false;
  uint32_t rwOhm = kWaterOpen;
  int32_t v1Uv = 0, v2Uv = 0;
  uint32_t wetForS = 0;    // while wet
};

struct PumpState {
  bool running = false;
  bool above = false, below = false;  // on / off condition holding since ...SinceMs
  uint64_t aboveSinceMs = 0;
  uint64_t belowSinceMs = 0;
  uint64_t startMs = 0;
  int32_t peakMa = 0;
  bool longReported = false;
};

class SensorEngine {
 public:
  using Sink = void (*)(void* ctx, const ylog::LogEventInput& ev);
  SensorEngine(Sink sink, void* ctx) : sink_(sink), ctx_(ctx) { configure(SensorConfig()); }
  // Asked before SENSOR_MISSING of a temperature / humidity sensor; false = not this time.
  using MissingGate = bool (*)(void* ctx, uint32_t dev);
  void setMissingGate(MissingGate g, void* ctx) {
    gate_ = g;
    gateCtx_ = ctx;
  }

  // Settings without the channel block: the channels as in 3.5.11 (ChannelConfig::fromV5).
  void configure(const SensorConfig& c) { configure(c, ChannelConfig::fromV5(c)); }
  // Voltage slot calibration and thresholds, pump flag and thresholds of each current slot (D108).
  void configure(const SensorConfig& c, const ChannelConfig& cc);
  // Forget a pump run without PUMP_OFF (after a zero calibration showed it was an offset).
  void clearPump(uint8_t ch) {
    if (ch < kCurrentSlots) pump_[ch] = PumpState();
  }
  // The built-in ADC reads current slot ch: its own pump thresholds apply (D66).
  void setCurrentInternal(uint8_t ch, bool internal) {
    if (ch < kCurrentSlots) internal_[ch] = internal;
  }
  const SensorConfig& config() const { return cfg_; }
  const ChannelConfig& channels() const { return cc_; }
  const PumpCfg& pumpCfg(uint8_t ch) const { return pumpCfg_[ch < kCurrentSlots ? ch : 0]; }

  // Forgets channels, pumps, norms and presence. announceMissing: devices reported absent next
  // get SENSOR_MISSING (true at start; false when simulation is switched on or off). Channels out of norm first
  // get ALARM_CLEARED with ENDED (before the simulation: as real records).
  void reset(bool sim, bool announceMissing);
  // V1 is read by INA226 #1 now (the app decides each voltage cycle): which channel the voltage slots 0, 4 and 8
  // belong to. A change ends the evaluation of the slots whose channel changes.
  void setV1Ina(bool v1Ina);
  bool v1Ina() const { return v1Ina_; }
  // Often (each loop of t_sens): ends the evaluation of channels without a value for 30 s and writes the life
  // sign. lastLogMs: when the log last stored a record from any task (nowMs time base).
  void tick(uint64_t nowMs, uint64_t lastLogMs);
  bool sim() const { return sim_; }

  // Last recorded values (D100). At start, after reset(), the log is fed newest record first: the newest
  // value record of a channel (VALUE; for voltage also NO_VOLTAGE / VOLTAGE_BACK; simulation records skipped)
  // becomes its last recorded value. The first reading then writes a reference record only if it differs from
  // that value by more than one step (voltage: or the no-voltage state differs); a channel without any record
  // in the log gets the reference as before.
  void restoreRecord(uint8_t type, uint8_t flags, uint32_t src, int32_t value);
  bool restored(uint32_t src) const;  // the last recorded value of this voltage / temperature / SHT source is known
  // After the log was cleared: forget the last recorded values, the next readings are written as first ones.
  void forgetRecorded();
  // DS18B20 renumbered (D108): T1..T8 start again (state, alarms, presence); nothing is written.
  void resetTemps();

  // Device answered (ok) or not. dev: SRC_DEV_ADS_V, SRC_DEV_ADS_I, SRC_DEV_SHT, SRC_DEV_INA, SRC_DEV_INA2,
  // SRC_TEMP + i, SRC_CURRENT + slot (current sensor signal).
  void presence(uint32_t dev, bool ok, uint64_t nowMs);
  Presence presenceOf(uint32_t dev) const;

  // Valid readings. Raw ADC microvolts for voltage and current (conversion and calibration here).
  // ch: voltage slot 0..8 / current slot 0..6 (journal source SRC_VOLT / SRC_CURRENT + slot, D108).
  void voltage(uint8_t ch, int32_t adcUv, uint64_t nowMs);     // ADS1115 #1 behind the 21:1 divider
  void voltageBus(uint8_t ch, int32_t busUv, uint64_t nowMs);  // INA226 bus voltage (no divider)
  void current(uint8_t ch, int32_t adcUv, uint64_t nowMs);     // HSTS016L clamp node voltage
  // INA226 shunt (D106) of the INA226 the slot reads (#1: SensorConfig, #2: ChannelConfig). ok = the chip answered
  // (= presence of the current sensor). A saturated register is out of range: no value, no pump start, a running
  // pump is kept as it is (never "Pump started" on an overload).
  void shuntCurrent(uint8_t ch, bool ok, int32_t shuntNv, bool saturated, uint64_t nowMs);
  InaCal shuntCal(uint8_t ch) const;
  void temperature(uint8_t idx, int32_t milliC, uint64_t nowMs);
  void humidity(int32_t rhMilli, int32_t enclosureMilliC, uint64_t nowMs);
  void water(const WaterSample& s, uint64_t nowMs);  // one two-phase cycle

  // Live state for the page.
  Reading volt(uint8_t ch) const { return ch < kVoltSlots ? volt_[ch].r : Reading(); }
  Reading amps(uint8_t ch) const { return ch < kCurrentSlots ? amp_[ch].r : Reading(); }
  Reading temp(uint8_t i) const { return i < kMaxTemps ? temp_[i].r : Reading(); }
  Reading rh() const { return rh_.r; }
  Reading enclosureTemp() const { return shtTemp_.r; }
  const PumpState& pump(uint8_t ch) const { return pump_[ch < kCurrentSlots ? ch : 0]; }
  int32_t lastAdcUv(uint8_t ch) const { return ch < kCurrentSlots ? lastCurrentUv_[ch] : 0; }
  int32_t lastShuntNv(uint8_t ch) const { return ch < kCurrentSlots ? lastShuntNv_[ch] : 0; }
  // INA226: last current before the magnitude, with the invert setting; magnitude with gain 1 (calibration).
  int32_t signedMa(uint8_t ch) const { return ch < kCurrentSlots ? signedMa_[ch] : 0; }
  int32_t shuntRawMa(uint8_t ch) const;
  int32_t clampRawMa(uint8_t ch) const;
  // Finished pump runs and their seconds today (UTC day of the summary) by slot; reset at a new day.
  uint16_t runsToday(uint8_t ch) const { return ch < kCurrentSlots && day_.day() == runsDay_ ? runsToday_[ch] : 0; }
  uint32_t secToday(uint8_t ch) const { return ch < kCurrentSlots && day_.day() == runsDay_ ? secToday_[ch] : 0; }
  bool outOfRange(uint32_t src) const;   // the reading is beyond the sensor's range now (SENSOR_RANGE, D109 page)
  // Out of norm now (the last edge written for this source was ALARM_RAISED), D111.
  bool alarmActive(uint32_t src) const;
  bool anyOutOfNorm() const;
  // The channel has Priority and a norm and is evaluated now (in or out of norm).
  bool normEvaluated(uint32_t src) const;
  bool noVoltage(uint8_t ch) const { return ch < kVoltSlots && volt_[ch].noVolt; }
  WaterView waterView(uint64_t nowMs) const;
  ysum::DayAccumulator& day() { return day_; }

 private:
  struct Alarm {  // a state change holding (no voltage)
    bool holding = false;
    uint64_t sinceMs = 0;
  };
  // Normal range of the channel behind a source now (resolved from the settings and V1's reader).
  struct NormCfg {
    bool on = false;          // Priority, a norm, channel switched on
    uint8_t chan = kChanCount;
    bool hasLo = false, hasHi = false;
    int32_t lo = 0, hi = 0;   // milli-units
    int32_t hyst = 0;         // back in norm only lo + hyst .. hi - hyst
    bool same(const NormCfg& o) const {
      return on == o.on && chan == o.chan && hasLo == o.hasLo && hasHi == o.hasHi && (!hasLo || lo == o.lo) &&
             (!hasHi || hi == o.hi);
    }
  };
  enum : uint8_t { NS_OFF, NS_IN, NS_OUT };
  struct NormState {
    uint8_t st = NS_OFF;
    bool ref = false;         // evaluation just started: a RAISED now gets REFERENCE
    bool holding = false;     // change condition holding since sinceMs
    uint64_t sinceMs = 0;
    uint64_t validMs = 0;     // last value
    int32_t last = 0;
  };
  struct Channel {
    Reading r;
    bool recorded = false;   // lastRec holds the last recorded value (written in this boot or restored)
    bool known = false;      // lastRec restored from the log, first reading not handled yet
    bool started = false;    // voltage, humidity: first reading after start / log clear handled
    bool haveRecMs = false;  // lastRecMs valid: the minimum gap counts from it
    int32_t lastRec = 0;
    uint64_t lastRecMs = 0;
    bool rangeOut = false;
    bool rangeLogged = false;
    uint64_t rangeAtMs = 0;  // last SENSOR_RANGE written
    // voltage only
    bool seenVoltage = false;  // a value of 1 V or more in this boot: NO_VOLTAGE may be written
    bool noVolt = false;
    bool noVoltLogged = false; // NO_VOLTAGE written, VOLTAGE_BACK pending
    bool knownNoVolt = false;  // restored: the last record was in the no-voltage state
    Alarm nv;                  // no-voltage change holding
  };

  void emit(ylog::LogEventInput ev);
  void measurement(uint8_t type, uint32_t src, int32_t milli, uint8_t metric, uint8_t unit, uint8_t flags = 0,
                   uint8_t severity = ylog::SEV_INFO);
  bool record(Channel& c, uint32_t src, int32_t v, int32_t step, uint8_t metric, uint8_t unit, uint64_t nowMs,
              uint8_t type = ylog::EV_VALUE);
  static void noteRecord(Channel& c, int32_t v, uint64_t nowMs);
  Channel* recordChannel(uint32_t src);
  static int normIndex(uint32_t src);
  static uint32_t normSrc(uint8_t i);
  static void normUnit(uint8_t i, uint8_t& metric, uint8_t& unit);
  NormCfg normCfgOf(uint8_t i) const;
  void resolveNorms();          // after a settings or V1 change: ends the evaluation where the norm changed
  void endNorm(uint8_t i);      // CLEARED + ENDED if out of norm; not evaluated
  void normSample(uint8_t i, int32_t v, uint64_t nowMs);
  void aliveRecord(uint64_t nowMs);
  bool rangeCheck(Channel& c, uint32_t src, bool out, int32_t v, uint8_t metric, uint8_t unit, uint64_t nowMs);
  void pumpSample(uint8_t ch, int32_t ma, uint64_t nowMs);
  void applyVoltage(uint8_t ch, int64_t terminalUv, bool out, uint64_t nowMs);
  bool voltageState(Channel& c, uint8_t ch, uint32_t src, int32_t mv, uint64_t nowMs);  // true: below the no-voltage threshold
  void humidityNote();
  void invalidateDevice(uint32_t dev);
  int devIndex(uint32_t dev) const;
  bool currentOn(uint8_t ch) const { return ch < 2 ? cfg_.currentOn(ch) : ch < kCurrentSlots; }

  Sink sink_;
  void* ctx_;
  MissingGate gate_ = nullptr;
  void* gateCtx_ = nullptr;
  SensorConfig cfg_;
  ChannelConfig cc_;
  PumpCfg pumpCfg_[kCurrentSlots];
  bool sim_ = false;
  bool announce_ = true;
  bool v1Ina_ = false;
  NormCfg norm_[kNormSlots];
  NormState ns_[kNormSlots];
  Channel volt_[kVoltSlots], amp_[kCurrentSlots], temp_[kMaxTemps], rh_, shtTemp_;
  PumpState pump_[kCurrentSlots];
  // Finished runs today by slot, for the Status screen (RAM only; the day summary keeps slots 0 and 1).
  uint16_t runsToday_[kCurrentSlots] = {};
  uint32_t secToday_[kCurrentSlots] = {};
  uint32_t runsDay_ = 0;
  int32_t lastCurrentUv_[kCurrentSlots] = {};
  int32_t lastShuntNv_[kCurrentSlots] = {};
  int32_t signedMa_[kCurrentSlots] = {};
  bool internal_[kCurrentSlots] = {};
  // water
  WaterState waterState_ = WaterState::Unknown;
  WaterSample waterLast_;
  bool waterFault_ = false, waterMeasured_ = false, waterHold_ = false;
  bool waterRef_ = false;  // after a log clear: write the current state as a reference
  uint32_t waterRw_ = kWaterOpen;
  uint64_t waterSinceMs_ = 0, wetStartMs_ = 0;
  static constexpr int kDevices = 8 + kCurrentSlots + kMaxTemps;  // ADS x2, SHT, INA226 x4, water
  struct Dev {
    Presence state = Presence::Unknown;  // after the 30 s rules
    bool rawOk = false;                  // last answer
    uint64_t rawSinceMs = 0;             // last answer unchanged since
    bool reportedOk = false;             // what the log says now
    bool lostLogged = false, foundLogged = false;
    uint64_t lostAtMs = 0, foundAtMs = 0;  // last SENSOR_LOST / SENSOR_FOUND written
    uint16_t flips = 0;                  // answer changes in the current hour
    uint64_t flipsSinceMs = 0;
  };
  Dev dev_[kDevices];
  ysum::DayAccumulator day_;
};

}  // namespace ysens
