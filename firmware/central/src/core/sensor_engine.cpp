#include "sensor_engine.h"

using namespace ylog;

namespace ysens {

static int32_t absDiff(int32_t a, int32_t b) { return a > b ? a - b : b - a; }

bool dailyMissingDevice(uint32_t dev) {
  return dev == SRC_DEV_SHT || (dev >= SRC_TEMP && dev < SRC_TEMP + kMaxTemps);
}

bool MissingDaily::allow(uint32_t dev, uint32_t utc) {
  char key[8];
  key[0] = 'm';
  const char* hex = "0123456789abcdef";
  key[1] = hex[(dev >> 4) & 15];
  key[2] = hex[dev & 15];
  key[3] = 0;
  uint32_t last = 0;
  size_t len = sizeof(last);
  bool have = kv_.get("ym-sens", key, ykv::Type::U32, &last, &len) == ykv::Result::Ok;
  if (have && !utc) return false;  // time unknown: once ever is enough until the time is known
  if (have && utc >= last && utc - last < kMissingEveryS) return false;
  uint32_t v = utc ? utc : 1;  // 1: written while the time was unknown
  kv_.set("ym-sens", key, ykv::Type::U32, &v, sizeof(v));
  return true;
}

void SensorEngine::reset(bool sim, bool announceMissing) {
  sim_ = sim;
  announce_ = announceMissing;
  for (Channel& c : volt_) c = Channel();
  for (Channel& c : amp_) c = Channel();
  for (Channel& c : temp_) c = Channel();
  rh_ = shtTemp_ = Channel();
  for (PumpState& p : pump_) p = PumpState();
  waterState_ = WaterState::Unknown;
  waterFault_ = waterMeasured_ = waterHold_ = waterRef_ = false;
  waterRw_ = kWaterOpen;
  for (Dev& d : dev_) d = Dev();
}

SensorEngine::Channel* SensorEngine::recordChannel(uint32_t src) {
  if (src >= SRC_VOLT && src < SRC_VOLT + kVoltChannels) return &volt_[src - SRC_VOLT];
  if (src >= SRC_TEMP && src < SRC_TEMP + kMaxTemps) return &temp_[src - SRC_TEMP];
  if (src == SRC_HUMIDITY) return &rh_;
  if (src == SRC_SHT_TEMP) return &shtTemp_;
  return nullptr;
}

void SensorEngine::restoreRecord(uint8_t type, uint8_t flags, uint32_t src, int32_t value) {
  if (flags & LF_SIM) return;
  bool volt = src >= SRC_VOLT && src < SRC_VOLT + kVoltChannels;
  if (type != EV_VALUE && !(volt && (type == EV_NO_VOLTAGE || type == EV_VOLTAGE_BACK))) return;
  Channel* c = recordChannel(src);
  if (!c || c->recorded || c->started) return;  // a newer record of this channel was already seen
  c->recorded = c->known = true;
  c->lastRec = value;
  if (volt) {
    c->knownNoVolt = type == EV_NO_VOLTAGE || (type == EV_VALUE && value < kNoVoltageMv);
    c->noVoltLogged = type == EV_NO_VOLTAGE;  // the log still waits for VOLTAGE_BACK
  }
}

void SensorEngine::forgetRecorded() {
  auto forget = [](Channel& c) {
    c.recorded = c.known = c.started = c.haveRecMs = c.knownNoVolt = c.noVoltLogged = false;
  };
  for (Channel& c : volt_) forget(c);
  for (Channel& c : amp_) forget(c);
  for (Channel& c : temp_) forget(c);
  forget(rh_);
  forget(shtTemp_);
  waterRef_ = waterState_ != WaterState::Unknown;  // unknown: the first cycle writes the reference anyway
}

void SensorEngine::emit(LogEventInput ev) {
  if (sim_) ev.flags |= LF_SIM;
  if (sink_) sink_(ctx_, ev);
}

void SensorEngine::measurement(uint8_t type, uint32_t src, int32_t milli, uint8_t metric, uint8_t unit, uint8_t flags,
                               uint8_t severity) {
  emit(LogEventInput::make(type, severity, src).measurement(milli, metric, unit).flag(flags));
}

// ---------- presence ----------

int SensorEngine::devIndex(uint32_t dev) const {
  if (dev == SRC_DEV_ADS_V) return 0;
  if (dev == SRC_DEV_ADS_I) return 1;
  if (dev == SRC_DEV_SHT) return 2;
  if (dev == SRC_DEV_INA) return 3;
  if (dev == SRC_WATER) return 4 + kCurrentChannels + kMaxTemps;
  if (dev >= SRC_CURRENT && dev < SRC_CURRENT + kCurrentChannels) return 4 + (int)(dev - SRC_CURRENT);
  if (dev >= SRC_TEMP && dev < SRC_TEMP + kMaxTemps) return 4 + kCurrentChannels + (int)(dev - SRC_TEMP);
  return -1;
}

Presence SensorEngine::presenceOf(uint32_t dev) const {
  int i = devIndex(dev);
  return i < 0 ? Presence::Unknown : dev_[i].state;
}

void SensorEngine::invalidateDevice(uint32_t dev) {
  if (dev == SRC_WATER) {
    // The last water state is kept: after the fault only a real change is written (no new reference).
    waterHold_ = false;
  } else if (dev == SRC_DEV_ADS_V) {
    for (Channel& c : volt_) c.r.valid = false;
  } else if (dev >= SRC_CURRENT && dev < SRC_CURRENT + kCurrentChannels) {
    amp_[dev - SRC_CURRENT].r.valid = false;
    pump_[dev - SRC_CURRENT] = PumpState();
  } else if (dev == SRC_DEV_ADS_I) {
    for (uint8_t ch = 0; ch < kCurrentChannels; ++ch) {
      amp_[ch].r.valid = false;
      pump_[ch] = PumpState();  // run end unknown: no PUMP_OFF
    }
  } else if (dev == SRC_DEV_SHT) {
    rh_.r.valid = shtTemp_.r.valid = false;
  } else if (dev >= SRC_TEMP && dev < SRC_TEMP + kMaxTemps) {
    temp_[dev - SRC_TEMP].r.valid = false;
  }
}

void SensorEngine::presence(uint32_t dev, bool ok, uint64_t nowMs) {
  int i = devIndex(dev);
  if (i < 0) return;
  // Optional devices: the humidity sensor, and the INA226 (the divider stands in for it).
  uint8_t sev = dev == SRC_DEV_SHT || dev == SRC_DEV_INA ? SEV_INFO : SEV_WARN;
  Dev& d = dev_[i];
  if (d.state == Presence::Unknown) {  // first answer: present silently, missing once
    d.rawOk = d.reportedOk = ok;
    d.rawSinceMs = nowMs;
    d.state = ok ? Presence::Present : Presence::Missing;
    if (!ok && announce_ && (!dailyMissingDevice(dev) || !gate_ || gate_(gateCtx_, dev)))
      emit(LogEventInput::make(EV_SENSOR_MISSING, sev, dev));
    return;
  }
  if (ok != d.rawOk) {
    d.rawOk = ok;
    d.rawSinceMs = nowMs;
    if (d.flips++ == 0) d.flipsSinceMs = nowMs;
  }
  uint64_t held = nowMs - d.rawSinceMs;
  if (d.state == Presence::Present && !ok && held >= kLostAfterMs) {
    d.state = Presence::Lost;
    invalidateDevice(dev);
  } else if (d.state != Presence::Present && ok && held >= kFoundAfterMs) {
    d.state = Presence::Present;
  }
  bool nowOk = d.state == Presence::Present;
  if (nowOk != d.reportedOk) {
    bool& logged = nowOk ? d.foundLogged : d.lostLogged;
    uint64_t& at = nowOk ? d.foundAtMs : d.lostAtMs;
    if (!logged || nowMs - at >= kSameEventGapMs) {
      emit(LogEventInput::make(nowOk ? EV_SENSOR_FOUND : EV_SENSOR_LOST, nowOk ? (uint8_t)SEV_INFO : sev, dev));
      logged = true;
      at = nowMs;
      d.reportedOk = nowOk;
    }
  }
  if (d.flips && nowMs - d.flipsSinceMs >= kUnstableWindowMs) {
    if (d.flips >= kUnstableMinFlips) emit(LogEventInput::make(EV_SENSOR_UNSTABLE, sev, dev).count(d.flips));
    d.flips = 0;
  }
}

// ---------- recording rules ----------

void SensorEngine::noteRecord(Channel& c, int32_t v, uint64_t nowMs) {
  c.recorded = c.haveRecMs = true;
  c.known = false;
  c.lastRec = v;
  c.lastRecMs = nowMs;
}

// A value is written after a change of at least one step, at most once per gapS (D100). The first reading after
// start writes a reference record, unless the log already ends with a value within one step of it.
bool SensorEngine::record(Channel& c, uint32_t src, int32_t v, int32_t step, uint8_t metric, uint8_t unit,
                          uint64_t nowMs, uint8_t type) {
  bool first = !c.recorded || c.known;
  if (c.known) {
    c.known = false;
    if (absDiff(v, c.lastRec) <= step) return false;  // unchanged since the last record in the log
  } else if (c.recorded && (absDiff(v, c.lastRec) < step ||
                            (c.haveRecMs && nowMs - c.lastRecMs < (uint64_t)cfg_.gapS * 1000))) {
    return false;
  }
  measurement(type, src, v, metric, unit, first && type == EV_VALUE ? LF_REFERENCE : 0);
  noteRecord(c, v, nowMs);
  return true;
}

void SensorEngine::checkAlarm(Alarm& a, bool low, uint32_t src, int32_t v, int32_t limit, int32_t hyst,
                              uint8_t metric, uint8_t unit, uint64_t nowMs) {
  bool raise = low ? v < limit : v > limit;
  bool clear = low ? v >= limit + hyst : v <= limit - hyst;
  bool want = a.active ? clear : raise;
  if (!want) {
    a.holding = false;
    return;
  }
  if (!a.holding) {
    a.holding = true;
    a.sinceMs = nowMs;
  }
  if (nowMs - a.sinceMs < kAlarmHoldMs) return;
  a.active = !a.active;
  a.holding = false;
  if (a.active) measurement(EV_ALARM_RAISED, src, v, metric, unit, LF_THRESHOLD, SEV_ALARM);
  else measurement(EV_ALARM_CLEARED, src, v, metric, unit);
}

bool SensorEngine::rangeCheck(Channel& c, uint32_t src, bool out, int32_t v, uint8_t metric, uint8_t unit,
                              uint64_t nowMs) {
  if (out && !c.rangeOut && (!c.rangeLogged || nowMs - c.rangeAtMs >= kSameEventGapMs)) {
    measurement(EV_SENSOR_RANGE, src, v, metric, unit, 0, SEV_WARN);
    c.rangeLogged = true;
    c.rangeAtMs = nowMs;
  }
  c.rangeOut = out;
  if (out) c.r.valid = false;
  return !out;
}

bool SensorEngine::alarmActive(uint32_t src) const {
  const Channel* c = nullptr;
  if (src >= SRC_VOLT && src < SRC_VOLT + kVoltChannels) c = &volt_[src - SRC_VOLT];
  else if (src >= SRC_TEMP && src < SRC_TEMP + kMaxTemps) c = &temp_[src - SRC_TEMP];
  return c && (c->low.active || c->high.active);
}

// ---------- channels ----------

void SensorEngine::voltage(uint8_t ch, int32_t adcUv, uint64_t nowMs) {
  applyVoltage(ch, (int64_t)adcUv * kVoltageDivider, adcUv > kAdcRangeHighUv || adcUv < kAdcRangeLowUv, nowMs);
}

void SensorEngine::voltageBus(uint8_t ch, int32_t busUv, uint64_t nowMs) {
  applyVoltage(ch, busUv, busUv > (int64_t)kInaLimitMv * 1000 || busUv < 0, nowMs);
}

void SensorEngine::applyVoltage(uint8_t ch, int64_t terminalUv, bool out, uint64_t nowMs) {
  if (!cfg_.voltOn(ch)) return;
  Channel& c = volt_[ch];
  uint32_t src = SRC_VOLT + ch;
  int32_t mv = calibratedMv(terminalUv, cfg_.volt[ch]);
  if (!rangeCheck(c, src, out, mv, MET_VOLTAGE, UNIT_V, nowMs)) return;
  c.r = {true, mv};
  if (sim_) day_.markSim();
  if (ch == 0) day_.addV1(mv);
  if (!c.started) {  // first reading after start or a log clear: the state as it is, a reference record only
    c.started = true;
    c.noVolt = mv < kNoVoltageMv;
    bool same = c.known && (c.knownNoVolt ? c.noVolt : !c.noVolt && absDiff(mv, c.lastRec) <= cfg_.stepMv);
    if (!same) c.noVoltLogged = false;  // a NO_VOLTAGE from the log is closed by this reference
    c.known = false;
    if (!same) {
      measurement(EV_VALUE, src, mv, MET_VOLTAGE, UNIT_V, LF_REFERENCE);
      noteRecord(c, mv, nowMs);
    }
    voltageState(c, ch, src, mv, nowMs);
    return;
  }
  bool low = voltageState(c, ch, src, mv, nowMs);
  if (!low && !c.noVolt) record(c, src, mv, cfg_.stepMv, MET_VOLTAGE, UNIT_V, nowMs);  // no values without voltage
}

bool SensorEngine::voltageState(Channel& c, uint8_t ch, uint32_t src, int32_t mv, uint64_t nowMs) {
  bool low = mv < kNoVoltageMv + (c.noVolt ? cfg_.stepMv : 0);  // hysteresis: one step
  if (low == c.noVolt) {
    c.nv.holding = false;
  } else {
    if (!c.nv.holding) {
      c.nv.holding = true;
      c.nv.sinceMs = nowMs;
    }
    if (nowMs - c.nv.sinceMs >= kAlarmHoldMs) {
      c.nv.holding = false;
      c.noVolt = low;
      // One record on entering the state and one on leaving it (D100).
      if (low && c.seenVoltage) {
        measurement(EV_NO_VOLTAGE, src, mv, MET_VOLTAGE, UNIT_V, 0, SEV_ALARM);
        c.noVoltLogged = true;
      } else if (!low && c.noVoltLogged) {
        measurement(EV_VOLTAGE_BACK, src, mv, MET_VOLTAGE, UNIT_V);
        c.noVoltLogged = false;
      } else {
        measurement(EV_VALUE, src, mv, MET_VOLTAGE, UNIT_V);
      }
      noteRecord(c, mv, nowMs);
    }
  }
  if (!c.noVolt && !low) c.seenVoltage = true;
  if (low || c.noVolt) {  // no voltage: not a low alarm
    c.low.holding = c.high.holding = false;
    return low;
  }
  const VoltChannel& v = cfg_.volt[ch];
  if (mv >= v.lowMv && mv <= v.highMv) c.seenNormal = true;
  if (!c.seenNormal) return low;  // out of limits since start: no alarm event
  checkAlarm(c.low, true, src, mv, v.lowMv, cfg_.stepMv, MET_VOLTAGE, UNIT_V, nowMs);
  checkAlarm(c.high, false, src, mv, v.highMv, cfg_.stepMv, MET_VOLTAGE, UNIT_V, nowMs);
  return low;
}

void SensorEngine::temperature(uint8_t idx, int32_t mc, uint64_t nowMs) {
  if (idx >= kMaxTemps) return;
  Channel& c = temp_[idx];
  uint32_t src = SRC_TEMP + idx;
  if (!rangeCheck(c, src, mc < -55000 || mc > 125000, mc, MET_TEMPERATURE, UNIT_C, nowMs)) return;
  c.r = {true, mc};
  if (sim_) day_.markSim();
  if (idx == 0) day_.addT1(mc);
  record(c, src, mc, cfg_.stepMc, MET_TEMPERATURE, UNIT_C, nowMs);
  checkAlarm(c.low, true, src, mc, cfg_.tempLowC10 * 100, cfg_.stepMc, MET_TEMPERATURE, UNIT_C, nowMs);
  checkAlarm(c.high, false, src, mc, cfg_.tempHighC10 * 100, cfg_.stepMc, MET_TEMPERATURE, UNIT_C, nowMs);
}

void SensorEngine::humidity(int32_t rhMilli, int32_t enclosureMilliC, uint64_t nowMs) {
  rh_.r = {true, rhMilli};
  shtTemp_.r = {true, enclosureMilliC};
  if (sim_) day_.markSim();
  day_.addHumidity(rhMilli);
  if (!rh_.started) {  // reference records after start (humidity never records on change), unless unchanged
    rh_.started = true;
    record(rh_, SRC_HUMIDITY, rhMilli, kHumidityStepMilli, MET_HUMIDITY, UNIT_RH, nowMs);
    record(shtTemp_, SRC_SHT_TEMP, enclosureMilliC, cfg_.stepMc, MET_TEMPERATURE, UNIT_C, nowMs);
  }
}

// ---------- bilge water (D69) ----------

void SensorEngine::water(const WaterSample& s, uint64_t nowMs) {
  if (!cfg_.waterOn) return;
  waterLast_ = s;
  waterMeasured_ = true;
  bool healthy = waterSampleHealthy(s);
  presence(SRC_WATER, healthy, nowMs);  // MISSING at start, LOST / FOUND by the 30 s rules
  waterFault_ = !healthy;
  if (!healthy) return;
  if (sim_) day_.markSim();
  waterRw_ = waterResistance(s);
  bool wet = waterRw_ < cfg_.waterWetOhm;
  bool dry = waterRw_ > cfg_.waterDryOhm;  // open electrodes count as dry
  if (waterState_ == WaterState::Unknown) {  // first cycle (start, after a fault): reference record
    waterState_ = wet ? WaterState::Wet : WaterState::Dry;
    measurement(EV_VALUE, SRC_WATER, wet ? 1000 : 0, MET_WATER, UNIT_STATE, LF_REFERENCE);
    if (wet) {
      wetStartMs_ = nowMs;
      day_.addWaterAppeared();
    }
    waterHold_ = false;
    return;
  }
  if (waterRef_) {  // log cleared: the current state starts the new log
    waterRef_ = false;
    measurement(EV_VALUE, SRC_WATER, waterState_ == WaterState::Wet ? 1000 : 0, MET_WATER, UNIT_STATE, LF_REFERENCE);
  }
  bool toward = waterState_ == WaterState::Dry ? wet : dry;
  if (!toward) {
    waterHold_ = false;
    return;
  }
  if (!waterHold_) {
    waterHold_ = true;
    waterSinceMs_ = nowMs;
  }
  uint32_t delayS = waterState_ == WaterState::Dry ? cfg_.waterOnDelayS : cfg_.waterOffDelayS;
  if (delayS < kWaterMinDebounceS) delayS = kWaterMinDebounceS;
  if (nowMs - waterSinceMs_ < (uint64_t)delayS * 1000) return;
  waterHold_ = false;
  if (waterState_ == WaterState::Dry) {
    waterState_ = WaterState::Wet;
    wetStartMs_ = waterSinceMs_;  // water was there from the first wet cycle
    day_.addWaterAppeared();
    emit(LogEventInput::make(EV_WATER_ON, SEV_WARN, SRC_WATER).value((int32_t)(waterRw_ > 0x7FFFFFFF ? 0x7FFFFFFF : waterRw_)));
  } else {
    waterState_ = WaterState::Dry;
    uint32_t sec = (uint32_t)((waterSinceMs_ - wetStartMs_ + 500) / 1000);  // until the first dry cycle
    day_.addWaterSeconds(sec);
    emit(LogEventInput::make(EV_WATER_OFF, SEV_INFO, SRC_WATER).count(sec));
  }
}

WaterView SensorEngine::waterView(uint64_t nowMs) const {
  WaterView v;
  v.state = waterState_;
  v.fault = waterFault_;
  v.measured = waterMeasured_;
  v.rwOhm = waterRw_;
  v.v1Uv = waterLast_.v1Uv;
  v.v2Uv = waterLast_.v2Uv;
  if (waterState_ == WaterState::Wet) v.wetForS = (uint32_t)((nowMs - wetStartMs_) / 1000);
  return v;
}

// Humidity is written next to pump events (DESIGN_NOTES.md spec section 3), only when it changed since the last record.
void SensorEngine::humidityNote() {
  if (!rh_.r.valid || (rh_.recorded && absDiff(rh_.r.value, rh_.lastRec) < kHumidityStepMilli)) return;
  measurement(EV_VALUE, SRC_HUMIDITY, rh_.r.value, MET_HUMIDITY, UNIT_RH);
  rh_.recorded = true;
  rh_.known = false;
  rh_.lastRec = rh_.r.value;
}

void SensorEngine::current(uint8_t ch, int32_t adcUv, uint64_t nowMs) {
  if (!cfg_.currentOn(ch)) return;
  Channel& c = amp_[ch];
  uint32_t src = SRC_CURRENT + ch;
  lastCurrentUv_[ch] = adcUv;
  bool signal = adcUv >= kNodeMinUv && adcUv <= kNodeMaxUv;
  presence(src, signal, nowMs);
  // Pumps are detected only while the sensor counts as present (D101): a sensor missing at start or lost gives no
  // pump run, and a run is never left "running" by a signal that came and went before the sensor was found.
  // While present, a run survives short dropouts and is dropped when the sensor is declared lost (30 s).
  bool present = presenceOf(src) == Presence::Present;
  if (!present) pump_[ch] = PumpState();  // no PUMP_OFF: the end of the run is unknown
  if (!signal) {
    c.r.valid = false;
    return;
  }
  int32_t ma = currentMa(adcUv, cfg_.zeroUv[ch]);
  bool out = ma > kCurrentRangeMa || ma < -kCurrentRangeMa;
  if (!rangeCheck(c, src, out, ma, MET_CURRENT, UNIT_A, nowMs)) {
    // Saturated: the pump is certainly running, keep the detector going with the limit value.
    if (present) pumpSample(ch, kCurrentRangeMa, nowMs);
    return;
  }
  c.r = {true, ma};
  if (sim_) day_.markSim();
  record(c, src, ma, kDebugCurrentStepMa, MET_CURRENT, UNIT_A, nowMs, EV_DEBUG_VALUE);
  if (present) pumpSample(ch, ma, nowMs);
}

void SensorEngine::pumpSample(uint8_t ch, int32_t ma, uint64_t nowMs) {
  PumpState& p = pump_[ch];
  uint32_t src = SRC_CURRENT + ch;
  uint16_t onMa = internal_[ch] ? cfg_.pumpOnMaInt : cfg_.pumpOnMa;
  uint16_t offMa = internal_[ch] ? cfg_.pumpOffMaInt : cfg_.pumpOffMa;
  if (!p.running) {
    if (ma < onMa) {
      p.above = false;
      return;
    }
    if (!p.above) {
      p.above = true;
      p.aboveSinceMs = nowMs;
      p.peakMa = ma;
    }
    if (ma > p.peakMa) p.peakMa = ma;
    if (nowMs - p.aboveSinceMs < cfg_.pumpOnMs) return;
    p.running = true;
    p.startMs = p.aboveSinceMs;
    p.below = false;
    p.longReported = false;
    measurement(EV_PUMP_ON, src, ma, MET_CURRENT, UNIT_A);
    humidityNote();
    return;
  }
  if (ma > p.peakMa) p.peakMa = ma;
  if (!p.longReported && nowMs - p.startMs >= (uint64_t)cfg_.pumpLongMin * 60000) {
    p.longReported = true;
    emit(LogEventInput::make(EV_PUMP_LONG_RUN, SEV_ALARM, src).value(cfg_.pumpLongMin));
  }
  if (ma >= offMa) {
    p.below = false;
    return;
  }
  if (!p.below) {
    p.below = true;
    p.belowSinceMs = nowMs;
  }
  if (nowMs - p.belowSinceMs < cfg_.pumpOffMs) return;
  uint32_t seconds = (uint32_t)((p.belowSinceMs - p.startMs + 500) / 1000);
  int32_t peakCa = p.peakMa / 10;
  emit(LogEventInput::make(EV_PUMP_OFF, SEV_INFO, src).pumpOff(seconds, (uint16_t)(peakCa > 0xFFFF ? 0xFFFF : peakCa)));
  humidityNote();
  day_.addPumpRun(ch, seconds);
  p = PumpState();
}

}  // namespace ysens
