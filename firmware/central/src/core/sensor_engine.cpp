#include "sensor_engine.h"

using namespace ylog;

namespace ysens {

static int32_t absDiff(int32_t a, int32_t b) { return a > b ? a - b : b - a; }

bool dailyMissingDevice(uint32_t dev) {
  return dev == SRC_DEV_SHT || dev == SRC_DEV_INA2 || dev == SRC_DEV_INA3 || dev == SRC_DEV_INA4 ||
         (dev >= SRC_TEMP && dev < SRC_TEMP + kMaxTemps);
}

void SensorEngine::configure(const SensorConfig& c, const ChannelConfig& cc) {
  cfg_ = c;
  cc_ = cc;
  for (uint8_t s = 0; s < kCurrentSlots; ++s) {
    CurId k = curOfSlot(s, c);
    PumpCfg p = k == kCurIds ? PumpCfg() : cc.pump[k];
    p.pump = k != kCurIds && cc.prioOn(chanOfCur(k));  // pump runs: current channels with Priority (D111)
    if (!p.pump && pumpCfg_[s].pump) pump_[s] = PumpState();  // no longer a pump: forget the run (no PUMP_OFF)
    pumpCfg_[s] = p;
  }
  resolveNorms();
}

void SensorEngine::setV1Ina(bool v1Ina) {
  if (v1Ina == v1Ina_) return;
  v1Ina_ = v1Ina;
  resolveNorms();
}

// ---------- normal range (D111 section 7) ----------

int SensorEngine::normIndex(uint32_t src) {
  if (src >= SRC_VOLT && src < SRC_VOLT + kVoltSlots) return (int)(src - SRC_VOLT);
  if (src >= SRC_CURRENT && src < SRC_CURRENT + kCurrentSlots) return kVoltSlots + (int)(src - SRC_CURRENT);
  if (src >= SRC_TEMP && src < SRC_TEMP + kMaxTemps) return kVoltSlots + kCurrentSlots + (int)(src - SRC_TEMP);
  if (src == SRC_SHT_TEMP) return kNormSlots - 3;
  if (src == SRC_HUMIDITY) return kNormSlots - 2;
  if (src == SRC_WATER) return kNormSlots - 1;
  return -1;
}

uint32_t SensorEngine::normSrc(uint8_t i) {
  if (i < kVoltSlots) return SRC_VOLT + i;
  if (i < kVoltSlots + kCurrentSlots) return SRC_CURRENT + (i - kVoltSlots);
  if (i < kVoltSlots + kCurrentSlots + kMaxTemps) return SRC_TEMP + (i - kVoltSlots - kCurrentSlots);
  return i == kNormSlots - 3 ? SRC_SHT_TEMP : i == kNormSlots - 2 ? SRC_HUMIDITY : SRC_WATER;
}

void SensorEngine::normUnit(uint8_t i, uint8_t& metric, uint8_t& unit) {
  if (i < kVoltSlots) metric = MET_VOLTAGE, unit = UNIT_V;
  else if (i < kVoltSlots + kCurrentSlots) metric = MET_CURRENT, unit = UNIT_A;
  else if (i < kNormSlots - 2) metric = MET_TEMPERATURE, unit = UNIT_C;
  else if (i == kNormSlots - 2) metric = MET_HUMIDITY, unit = UNIT_RH;
  else metric = MET_WATER, unit = UNIT_STATE;
}

SensorEngine::NormCfg SensorEngine::normCfgOf(uint8_t i) const {
  NormCfg k;
  uint32_t src = normSrc(i);
  ChanId id = chanOfSrc(src, cfg_, v1Ina_);
  k.chan = id;
  if (id == kChanCount || !cc_.prioOn(id)) return k;
  bool enabled = true;
  uint32_t b = chBit(id);
  k.hasLo = (cc_.hasLo & b) != 0;
  k.hasHi = (cc_.hasHi & b) != 0;
  if (i < kVoltSlots) {
    enabled = i < kVoltChannels ? cfg_.voltOn(i) : i == kVsDiv1 ? (cc_.extra & ChannelConfig::kDiv1) != 0
                                                                : cc_.inaVoltOn(chanInaN(id));
    const VoltChannel& v = cc_.voltOf(i, cfg_);
    k.lo = v.lowMv;
    k.hi = v.highMv;
    k.hyst = cfg_.stepMv;
  } else if (i < kVoltSlots + kCurrentSlots) {
    uint8_t slot = (uint8_t)(i - kVoltSlots);
    CurId c = curOfSlot(slot, cfg_);
    uint8_t n = inaOfCur(c);
    enabled = slot == 0 || (c == CUR_CLAMP2 ? cfg_.currentOn(1) : n ? cc_.inaCurrentOn(n, cfg_) : cc_.clamp1On(cfg_));
    k.lo = cc_.cur[c].loMa;
    k.hi = cc_.cur[c].hiMa;
    k.hyst = kDebugCurrentStepMa;
  } else if (id >= CH_T1 && id <= CH_T8) {
    k.lo = cc_.tempLow((uint8_t)(id - CH_T1), cfg_) * 100;
    k.hi = cc_.tempHigh((uint8_t)(id - CH_T1), cfg_) * 100;
    k.hyst = cfg_.stepMc;
  } else if (id == CH_SHT_T) {
    k.lo = cc_.shtLowC10 * 100;
    k.hi = cc_.shtHighC10 * 100;
    k.hyst = cfg_.stepMc;
  } else if (id == CH_SHT_H) {
    k.lo = cc_.rhLow * 1000;
    k.hi = cc_.rhHigh * 1000;
    k.hyst = kHumidityStepMilli;
  } else {  // water: out of norm = wet
    enabled = cfg_.waterOn != 0;
    k.hasLo = k.hasHi = false;
    k.on = enabled;
    return k;
  }
  if (k.hasLo && k.hasHi && k.hyst > (k.hi - k.lo) / 4) k.hyst = (k.hi - k.lo) / 4;  // a narrow range can be left
  k.on = enabled && (k.hasLo || k.hasHi);
  return k;
}

void SensorEngine::resolveNorms() {
  for (uint8_t i = 0; i < kNormSlots; ++i) {
    NormCfg k = normCfgOf(i);
    if (!k.same(norm_[i])) endNorm(i);  // priority, norm, channel or its source changed: evaluated anew
    norm_[i] = k;
  }
}

void SensorEngine::endNorm(uint8_t i) {
  NormState& s = ns_[i];
  if (s.st == NS_OUT) {
    uint8_t metric, unit;
    normUnit(i, metric, unit);
    measurement(EV_ALARM_CLEARED, normSrc(i), 0, metric, unit, LF_ENDED);
  }
  s = NormState();
}

void SensorEngine::normSample(uint8_t i, int32_t v, uint64_t nowMs) {
  if (i >= kNormSlots || !norm_[i].on) return;
  const NormCfg& k = norm_[i];
  NormState& s = ns_[i];
  if (s.st == NS_OFF) {  // evaluation starts: in norm until a change holds 10 s
    s.st = NS_IN;
    s.ref = true;
    s.holding = false;
  }
  s.validMs = nowMs;
  s.last = v;
  bool volt = i < kVoltSlots, water = i == kNormSlots - 1;
  bool noVolt = volt && v < kNoVoltageMv;
  bool above = !water && k.hasHi && v > k.hi;
  bool raise = water ? v != 0 : noVolt || above || (k.hasLo && v < k.lo);
  bool clear = water ? v == 0
                     : (!volt || v >= kNoVoltageMv + cfg_.stepMv) && (!k.hasLo || v >= k.lo + k.hyst) &&
                           (!k.hasHi || v <= k.hi - k.hyst);
  bool want = s.st == NS_OUT ? clear : raise;
  if (!want) {
    s.holding = false;
    if (s.st == NS_IN) s.ref = false;  // seen in norm: a later exit is an ordinary edge
    return;
  }
  if (!s.holding) {
    s.holding = true;
    s.sinceMs = nowMs;
  }
  if (nowMs - s.sinceMs < kAlarmHoldMs) return;
  s.holding = false;
  uint8_t metric, unit;
  normUnit(i, metric, unit);
  if (s.st == NS_IN) {
    s.st = NS_OUT;
    uint8_t f = LF_THRESHOLD | (above && !noVolt ? LF_HIGH : 0) | (s.ref ? LF_REFERENCE : 0);
    s.ref = false;
    measurement(EV_ALARM_RAISED, normSrc(i), v, metric, unit, f, SEV_ALARM);
  } else {
    s.st = NS_IN;
    measurement(EV_ALARM_CLEARED, normSrc(i), v, metric, unit);
  }
}

void SensorEngine::tick(uint64_t nowMs, uint64_t lastLogMs) {
  bool out = false;
  for (uint8_t i = 0; i < kNormSlots; ++i) {
    NormState& s = ns_[i];
    if (s.st != NS_OFF && nowMs - s.validMs > kNullEndMs) endNorm(i);  // sensor lost, beyond range, water fault
    out = out || s.st == NS_OUT;
  }
  if (out && nowMs - lastLogMs >= kAliveMs) aliveRecord(nowMs);
}

// Life sign (G2): VALUE of the first channel out of norm in description order, its last value, no flags; it
// becomes the channel's last recorded value (D100).
void SensorEngine::aliveRecord(uint64_t nowMs) {
  for (uint8_t id = 0; id < kChanCount; ++id) {
    for (uint8_t i = 0; i < kNormSlots; ++i) {
      if (norm_[i].chan != id || ns_[i].st != NS_OUT) continue;
      uint32_t src = normSrc(i);
      uint8_t metric, unit;
      normUnit(i, metric, unit);
      measurement(EV_VALUE, src, ns_[i].last, metric, unit);
      Channel* c = i >= kVoltSlots && i < kVoltSlots + kCurrentSlots ? &amp_[i - kVoltSlots] : recordChannel(src);
      if (c) noteRecord(*c, ns_[i].last, nowMs);
      return;
    }
  }
}

bool SensorEngine::anyOutOfNorm() const {
  for (const NormState& s : ns_)
    if (s.st == NS_OUT) return true;
  return false;
}

bool SensorEngine::normEvaluated(uint32_t src) const {
  int i = normIndex(src);
  return i >= 0 && norm_[i].on && ns_[i].st != NS_OFF;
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
  for (uint8_t i = 0; i < kNormSlots; ++i) endNorm(i);  // before the simulation flag changes
  sim_ = sim;
  announce_ = announceMissing;
  for (Channel& c : volt_) c = Channel();
  for (Channel& c : amp_) c = Channel();
  for (Channel& c : temp_) c = Channel();
  rh_ = shtTemp_ = Channel();
  for (uint8_t i = 0; i < kCurrentSlots; ++i) runsToday_[i] = 0, secToday_[i] = 0;
  for (PumpState& p : pump_) p = PumpState();
  waterState_ = WaterState::Unknown;
  waterFault_ = waterMeasured_ = waterHold_ = waterRef_ = false;
  waterRw_ = kWaterOpen;
  for (Dev& d : dev_) d = Dev();
}

void SensorEngine::resetTemps() {
  for (Channel& c : temp_) c = Channel();
  for (uint8_t i = 0; i < kMaxTemps; ++i) {
    int d = devIndex(SRC_TEMP + i);
    if (d >= 0) dev_[d] = Dev();
  }
}

SensorEngine::Channel* SensorEngine::recordChannel(uint32_t src) {
  if (src >= SRC_VOLT && src < SRC_VOLT + kVoltSlots) return &volt_[src - SRC_VOLT];
  if (src >= SRC_TEMP && src < SRC_TEMP + kMaxTemps) return &temp_[src - SRC_TEMP];
  if (src == SRC_HUMIDITY) return &rh_;
  if (src == SRC_SHT_TEMP) return &shtTemp_;
  return nullptr;
}

void SensorEngine::restoreRecord(uint8_t type, uint8_t flags, uint32_t src, int32_t value) {
  if (flags & LF_SIM) return;
  bool volt = src >= SRC_VOLT && src < SRC_VOLT + kVoltSlots;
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

bool SensorEngine::restored(uint32_t src) const {
  const Channel* c = const_cast<SensorEngine*>(this)->recordChannel(src);
  return c && c->recorded;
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
  for (NormState& s : ns_) s = NormState();  // the new log starts without edges: evaluated anew (REFERENCE)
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
  if (dev == SRC_DEV_INA2) return 4;
  if (dev == SRC_DEV_INA3) return 5;
  if (dev == SRC_DEV_INA4) return 6;
  if (dev == SRC_WATER) return 7;
  if (dev >= SRC_CURRENT && dev < SRC_CURRENT + kCurrentSlots) return 8 + (int)(dev - SRC_CURRENT);
  if (dev >= SRC_TEMP && dev < SRC_TEMP + kMaxTemps) return 8 + kCurrentSlots + (int)(dev - SRC_TEMP);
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
  } else if (dev >= SRC_CURRENT && dev < SRC_CURRENT + kCurrentSlots) {
    amp_[dev - SRC_CURRENT].r.valid = false;
    pump_[dev - SRC_CURRENT] = PumpState();
  } else if (dev == SRC_DEV_INA2 || dev == SRC_DEV_INA3 || dev == SRC_DEV_INA4) {
    volt_[kVsInaFirst + 1 + (dev == SRC_DEV_INA3) + 2 * (dev == SRC_DEV_INA4)].r.valid = false;  // shunt: own presence
  } else if (dev == SRC_DEV_ADS_I) {
    for (uint8_t ch = 0; ch < kCurrentSlots; ++ch) {
      CurId k = curOfSlot(ch, cfg_);
      if (k != CUR_CLAMP1 && k != CUR_CLAMP2) continue;  // INA226 shunts have their own presence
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
  // Optional devices: the humidity sensor, and the INA226 modules (the divider stands in for #1).
  uint8_t sev = dev == SRC_DEV_SHT || dev == SRC_DEV_INA || dev == SRC_DEV_INA2 || dev == SRC_DEV_INA3 ||
                        dev == SRC_DEV_INA4 ? SEV_INFO : SEV_WARN;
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
  int i = normIndex(src);
  return i >= 0 && ns_[i].st == NS_OUT;
}

// ---------- channels ----------

void SensorEngine::voltage(uint8_t ch, int32_t adcUv, uint64_t nowMs) {
  applyVoltage(ch, (int64_t)adcUv * kVoltageDivider, adcUv > kAdcRangeHighUv || adcUv < kAdcRangeLowUv, nowMs);
}

void SensorEngine::voltageBus(uint8_t ch, int32_t busUv, uint64_t nowMs) {
  applyVoltage(ch, busUv, busUv > (int64_t)kInaLimitMv * 1000 || busUv < 0, nowMs);
}

void SensorEngine::applyVoltage(uint8_t ch, int64_t terminalUv, bool out, uint64_t nowMs) {
  if (ch >= kVoltSlots || (ch < kVoltChannels && !cfg_.voltOn(ch))) return;  // slots 4..8: on when read
  Channel& c = volt_[ch];
  uint32_t src = SRC_VOLT + ch;
  int32_t mv = calibratedMv(terminalUv, cc_.voltOf(ch, cfg_));
  if (!rangeCheck(c, src, out, mv, MET_VOLTAGE, UNIT_V, nowMs)) return;
  c.r = {true, mv};
  if (sim_) day_.markSim();
  if (ch == 0) day_.addV1(mv);
  normSample(ch, mv, nowMs);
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
  (void)ch;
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
  normSample((uint8_t)normIndex(src), mc, nowMs);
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
  // SHT31 norms (D109, D111): with Priority only (off by default, as before).
  normSample((uint8_t)normIndex(SRC_SHT_TEMP), enclosureMilliC, nowMs);
  normSample((uint8_t)normIndex(SRC_HUMIDITY), rhMilli, nowMs);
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
    normSample(kNormSlots - 1, wet ? 1000 : 0, nowMs);
    return;
  }
  if (waterRef_) {  // log cleared: the current state starts the new log
    waterRef_ = false;
    measurement(EV_VALUE, SRC_WATER, waterState_ == WaterState::Wet ? 1000 : 0, MET_WATER, UNIT_STATE, LF_REFERENCE);
  }
  bool toward = waterState_ == WaterState::Dry ? wet : dry;
  if (!toward) {
    waterHold_ = false;
    normSample(kNormSlots - 1, waterState_ == WaterState::Wet ? 1000 : 0, nowMs);
    return;
  }
  if (!waterHold_) {
    waterHold_ = true;
    waterSinceMs_ = nowMs;
  }
  uint32_t delayS = waterState_ == WaterState::Dry ? cfg_.waterOnDelayS : cfg_.waterOffDelayS;
  if (delayS < kWaterMinDebounceS) delayS = kWaterMinDebounceS;
  if (nowMs - waterSinceMs_ < (uint64_t)delayS * 1000) {
    normSample(kNormSlots - 1, waterState_ == WaterState::Wet ? 1000 : 0, nowMs);
    return;
  }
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
  normSample(kNormSlots - 1, waterState_ == WaterState::Wet ? 1000 : 0, nowMs);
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
  if (!currentOn(ch)) return;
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
  int32_t ma = clampRawMa(ch);
  ma = (int32_t)((int64_t)ma * cc_.clampGainPpm[curOfSlot(ch, cfg_) == CUR_CLAMP2 ? 1 : 0] / 1000000);  // D109
  bool out = ma > kCurrentRangeMa || ma < -kCurrentRangeMa;
  if (!rangeCheck(c, src, out, ma, MET_CURRENT, UNIT_A, nowMs)) {
    // Saturated: the pump is certainly running, keep the detector going with the limit value.
    if (present) pumpSample(ch, kCurrentRangeMa, nowMs);
    return;
  }
  c.r = {true, ma};
  if (sim_) day_.markSim();
  record(c, src, ma, kDebugCurrentStepMa, MET_CURRENT, UNIT_A, nowMs, EV_DEBUG_VALUE);
  normSample((uint8_t)(kVoltSlots + ch), ma, nowMs);
  if (present) pumpSample(ch, ma, nowMs);
}

InaCal SensorEngine::shuntCal(uint8_t ch) const {
  uint8_t n = inaOfCur(curOfSlot(ch, cfg_));
  return cc_.inaCal(n ? n : 1, cfg_);
}

void SensorEngine::shuntCurrent(uint8_t ch, bool ok, int32_t shuntNv, bool saturated, uint64_t nowMs) {
  if (!currentOn(ch)) return;
  Channel& c = amp_[ch];
  uint32_t src = SRC_CURRENT + ch;
  presence(src, ok, nowMs);
  bool present = presenceOf(src) == Presence::Present;
  if (!present) pump_[ch] = PumpState();  // as for the clamp (D101): no PUMP_OFF, the end of the run is unknown
  if (!ok) {
    c.r.valid = false;
    return;
  }
  lastShuntNv_[ch] = shuntNv;
  InaCal k = shuntCal(ch);
  int32_t s = shuntMa(shuntNv, k.zeroNv, k.shuntUohm, k.gainPpm);
  if (k.invert) s = -s;
  signedMa_[ch] = s;
  int32_t ma = s < 0 ? -s : s;  // the pump draws current; the direction only matters for diagnostics
  if (!rangeCheck(c, src, saturated, saturated ? inaLimitMa(k.shuntUohm) : ma, MET_CURRENT, UNIT_A, nowMs))
    return;  // above the shunt range: not a pump start (D106)
  c.r = {true, ma};
  if (sim_) day_.markSim();
  record(c, src, ma, kDebugCurrentStepMa, MET_CURRENT, UNIT_A, nowMs, EV_DEBUG_VALUE);
  normSample((uint8_t)(kVoltSlots + ch), ma, nowMs);
  if (present) pumpSample(ch, ma, nowMs);
}

bool SensorEngine::outOfRange(uint32_t src) const {
  if (src >= SRC_CURRENT && src < SRC_CURRENT + kCurrentSlots) return amp_[src - SRC_CURRENT].rangeOut;
  if (src >= SRC_VOLT && src < SRC_VOLT + kVoltSlots) return volt_[src - SRC_VOLT].rangeOut;
  if (src >= SRC_TEMP && src < SRC_TEMP + kMaxTemps) return temp_[src - SRC_TEMP].rangeOut;
  return false;
}

int32_t SensorEngine::clampRawMa(uint8_t ch) const {
  if (ch >= kCurrentSlots) return 0;
  return currentMa(lastCurrentUv_[ch], cfg_.zeroUv[curOfSlot(ch, cfg_) == CUR_CLAMP2 ? 1 : 0]);
}

int32_t SensorEngine::shuntRawMa(uint8_t ch) const {
  if (ch >= kCurrentSlots) return 0;
  InaCal k = shuntCal(ch);
  int32_t m = shuntMa(lastShuntNv_[ch], k.zeroNv, k.shuntUohm, 1000000);
  return m < 0 ? -m : m;
}

void SensorEngine::pumpSample(uint8_t ch, int32_t ma, uint64_t nowMs) {
  PumpState& p = pump_[ch];
  uint32_t src = SRC_CURRENT + ch;
  if (!pumpCfg_[ch].pump) {  // not a pump (D108): the current is only measured
    p = PumpState();
    return;
  }
  uint16_t onMa = internal_[ch] ? cfg_.pumpOnMaInt : pumpCfg_[ch].onMa;
  uint16_t offMa = internal_[ch] ? cfg_.pumpOffMaInt : pumpCfg_[ch].offMa;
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
    if (nowMs - p.aboveSinceMs < pumpCfg_[ch].onMs) return;  // delays per channel (D109)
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
  if (nowMs - p.belowSinceMs < pumpCfg_[ch].offMs) return;
  uint32_t seconds = (uint32_t)((p.belowSinceMs - p.startMs + 500) / 1000);
  int32_t peakCa = p.peakMa / 10;
  emit(LogEventInput::make(EV_PUMP_OFF, SEV_INFO, src).pumpOff(seconds, (uint16_t)(peakCa > 0xFFFF ? 0xFFFF : peakCa)));
  humidityNote();
  if (ch < 2) day_.addPumpRun(ch, seconds);
  if (day_.day() != runsDay_) {
    for (uint8_t i = 0; i < kCurrentSlots; ++i) runsToday_[i] = 0, secToday_[i] = 0;
    runsDay_ = day_.day();
  }
  if (runsToday_[ch] < 0xFFFF) ++runsToday_[ch];
  secToday_[ch] += seconds;  // the daily summary keeps pump 1 and 2; the server counts the rest
  p = PumpState();
}

}  // namespace ysens
