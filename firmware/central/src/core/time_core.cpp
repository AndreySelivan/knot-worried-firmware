#include "time_core.h"

using namespace ylog;
using ysettings::Key;

namespace ytime {

static uint32_t absDiff(uint32_t a, uint32_t b) { return a > b ? a - b : b - a; }

static int field(const char* s, int n) {  // n decimal digits, spaces count as 0
  int v = 0;
  for (int i = 0; i < n; ++i) {
    char ch = s[i];
    if (ch == ' ') ch = '0';
    if (ch < '0' || ch > '9') return -1;
    v = v * 10 + (ch - '0');
  }
  return v;
}

uint32_t minValidFromBuild(const char* date, const char* time) {
  static const char kMonths[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  if (!date || !time) return kRtcMinUtc;
  int month = 0;
  for (int i = 0; i < 12; ++i)
    if (date[0] == kMonths[i * 3] && date[1] == kMonths[i * 3 + 1] && date[2] == kMonths[i * 3 + 2]) month = i + 1;
  if (!month || date[3] != ' ' || date[6] != ' ' || time[2] != ':' || time[5] != ':') return kRtcMinUtc;
  int day = field(date + 4, 2), year = field(date + 7, 4);
  int h = field(time, 2), m = field(time + 3, 2), s = field(time + 6, 2);
  if (day < 1 || day > 31 || year < 2000 || year > 2099 || h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59)
    return kRtcMinUtc;
  uint32_t build = civilToUnix(year, month, day, h, m, s);
  return build - kBuildMarginS < kRtcMinUtc ? kRtcMinUtc : build - kBuildMarginS;
}

void TimeService::setProbeIntervalS(uint32_t s) {
  if (s < 1) s = 1;
  probeMs_ = s * 1000;
}

uint64_t TimeService::nowUtcMs(uint64_t nowMs) const {
  if (!known_) return 0;
  return baseUtcMs_ + (nowMs - baseMonoMs_);
}

uint32_t TimeService::nowUtc(uint64_t nowMs) const { return (uint32_t)(nowUtcMs(nowMs) / 1000); }

Stamp TimeService::stamp(uint64_t nowMs) const {
  Stamp s;
  s.utc = nowUtc(nowMs);
  s.trust = trust();
  s.uptimeS = (uint32_t)(nowMs / 1000);
  return s;
}

void TimeService::setBase(uint64_t utcMs, uint64_t atMs, uint8_t trust) {
  known_ = true;
  baseUtcMs_ = utcMs;
  baseMonoMs_ = atMs;
  trust_ = trust;
  ++baseVersion_;
}

void TimeService::emit(LogEventInput ev, uint64_t nowMs) {
  if (sink_) sink_(ctx_, ev, stamp(nowMs));
}

// TIME_ANCHOR: offset = utc - uptime_s, taken from the same stamp as the record itself.
void TimeService::anchor(uint64_t nowMs) {
  Stamp s = stamp(nowMs);
  LogEventInput ev = LogEventInput::make(EV_TIME_ANCHOR);
  ev.count(s.utc - s.uptimeS);
  if (sink_) sink_(ctx_, ev, s);
  anchored_ = true;
}

uint8_t TimeService::srcTrust() const {
  return src_ == 2 ? TRUST_NTP : src_ == 1 ? TRUST_MANUAL : TRUST_NONE;
}

void TimeService::saveSrc(uint8_t src) {
  if (src_ == src) return;
  src_ = src;
  settings_.setNum(Key::TimeSource, src);
}

bool TimeService::writeRtc(uint32_t utc, uint8_t src) {
  if (!present_) return false;
  if (!rtc_.writeTime(utc)) {
    ++rtcErrors_;
    return false;
  }
  osfLogged_ = false;
  saveSrc(src);
  return true;
}

void TimeService::noteOsf(bool osf, uint64_t nowMs) {
  if (osf && !osfLogged_) {
    osfLogged_ = true;
    emit(LogEventInput::make(EV_RTC_FAULT, SEV_WARN).value(kFaultOsf), nowMs);
  }
}

// The module stopped answering: keep the running clock, start probing.
void TimeService::lost(uint64_t nowMs) {
  present_ = false;
  lastProbeMs_ = nowMs;
  emit(LogEventInput::make(EV_RTC_FAULT, SEV_WARN).value(kFaultNoResponse), nowMs);
}

bool TimeService::readRetry(uint32_t& utc, bool& valid, bool& osf) {
  for (int i = 0; i < 2; ++i) {
    if (rtc_.readTime(utc, valid, osf)) return true;
    ++rtcErrors_;
  }
  return false;
}

// Take the RTC time as the clock. With OSF the time is kept only if plausible, at trust 0.
void TimeService::adoptRtc(uint32_t utc, bool osf, uint64_t nowMs) {
  if (utc < minValid_) return;
  setBase((uint64_t)utc * 1000, nowMs, osf ? TRUST_NONE : srcTrust());
  if (!anchored_) anchor(nowMs);
}

void TimeService::begin(uint64_t nowMs) {
  int32_t src = settings_.getNum(Key::TimeSource);
  src_ = (src == 1 || src == 2) ? (uint8_t)src : 0;
  lastReadMs_ = lastProbeMs_ = nowMs;
  if (!rtc_.probe()) {
    present_ = false;
    emit(LogEventInput::make(EV_RTC_MISSING, SEV_WARN), nowMs);
    return;
  }
  present_ = true;
  startupRead(nowMs);
}

void TimeService::startupRead(uint64_t nowMs) {
  lastReadMs_ = nowMs;
  uint32_t utc = 0;
  bool valid = false, osf = false;
  if (!readRetry(utc, valid, osf)) {
    lost(nowMs);
    return;
  }
  if (!rtc_.ensureRunsOnBattery()) ++rtcErrors_;
  noteOsf(osf, nowMs);
  if (valid) adoptRtc(utc, osf, nowMs);
}

void TimeService::tick(uint64_t nowMs) {
  if (present_) {
    if (nowMs - lastReadMs_ >= kRtcReadEveryMs) periodicRead(nowMs);
  } else if (nowMs - lastProbeMs_ >= probeMs_) {
    lastProbeMs_ = nowMs;
    if (rtc_.probe()) appeared(nowMs);
  }
}

void TimeService::periodicRead(uint64_t nowMs) {
  lastReadMs_ = nowMs;
  uint32_t utc = 0;
  bool valid = false, osf = false;
  if (!readRetry(utc, valid, osf)) {
    lost(nowMs);
    return;
  }
  noteOsf(osf, nowMs);
  bool usable = valid && !osf && utc >= minValid_;
  if (!usable) {
    // RTC lost its time while we still have a confirmed one: put it back.
    if (known_ && trust_ > TRUST_NONE) writeRtc(nowUtc(nowMs), trust_);
    return;
  }
  if (!known_) {
    adoptRtc(utc, false, nowMs);
    return;
  }
  if (absDiff(utc, nowUtc(nowMs)) >= kRtcDriftFixS) setBase((uint64_t)utc * 1000, nowMs, trust_);
}

// The module answers again after a probe.
void TimeService::appeared(uint64_t nowMs) {
  present_ = true;
  lastReadMs_ = nowMs;
  emit(LogEventInput::make(EV_RTC_DETECTED), nowMs);
  uint32_t utc = 0;
  bool valid = false, osf = false;
  if (!readRetry(utc, valid, osf)) {
    lost(nowMs);
    return;
  }
  if (!rtc_.ensureRunsOnBattery()) ++rtcErrors_;
  noteOsf(osf, nowMs);
  bool usable = valid && !osf && utc >= minValid_;
  if (!known_) {
    if (valid) adoptRtc(utc, osf, nowMs);
    return;
  }
  uint32_t sys = nowUtc(nowMs);
  if (usable && absDiff(utc, sys) <= kNtpToleranceS) return;  // agrees with our clock
  if (trust_ > TRUST_NONE) writeRtc(sys, trust_);              // our time came from NTP or the user
  else if (usable) setBase((uint64_t)utc * 1000, nowMs, srcTrust());
}

void TimeService::onNtp(uint64_t utcMs, uint64_t atMs, uint64_t nowMs) {
  if (!ntpEnabled_) return;
  uint64_t ntpMsNow = utcMs + (nowMs - atMs);
  uint32_t ntp = (uint32_t)(ntpMsNow / 1000);
  if (ntp < minValid_) return;

  bool refKnown = false, rtcNeedsWrite = false;
  uint32_t ref = 0;
  if (present_) {
    uint32_t utc = 0;
    bool valid = false, osf = false;
    if (readRetry(utc, valid, osf)) {
      noteOsf(osf, nowMs);
      if (valid && !osf && utc >= minValid_) {
        ref = utc;
        refKnown = true;
      }
      rtcNeedsWrite = !refKnown || absDiff(ntp, ref) > kNtpToleranceS;
    } else {
      lost(nowMs);
    }
  }
  if (!refKnown && known_) {
    ref = nowUtc(nowMs);
    refKnown = true;
  }
  bool corrected = !refKnown || absDiff(ntp, ref) > kNtpToleranceS || rtcNeedsWrite;

  setBase(ntpMsNow, nowMs, TRUST_NTP);
  ntpThisBoot_ = true;
  lastNtpUtc_ = ntp;
  if (present_) {
    if (rtcNeedsWrite) writeRtc(ntp, 2);
    else saveSrc(2);  // RTC agrees; NTP now vouches for it
  }
  if (corrected) {
    lastCorrection_ = refKnown ? (int32_t)((int64_t)ntp - (int64_t)ref) : 0;
    emit(LogEventInput::make(EV_TIME_SYNCED).value(lastCorrection_), nowMs);
    anchor(nowMs);
  } else if (!anchored_) {
    anchor(nowMs);
  }
}

SetResult TimeService::setByUser(uint32_t utc, uint64_t nowMs) {
  if (utc < minValid_ || utc > kRtcMaxUtc) return SetResult::Invalid;
  if (ntpThisBoot_ && ntpEnabled_) return SetResult::NtpWins;
  uint32_t old = known_ ? nowUtc(nowMs) : 0;
  setBase((uint64_t)utc * 1000, nowMs, TRUST_MANUAL);
  bool rtcOk = !present_ || writeRtc(utc, 1);
  LogEventInput ev = LogEventInput::make(EV_TIME_SET_BY_USER);
  ev.count(old);
  emit(ev, nowMs);
  anchor(nowMs);
  return rtcOk ? SetResult::Ok : SetResult::RtcWriteFailed;
}

TimeStatus TimeService::status(uint64_t nowMs) {
  TimeStatus s = {};
  s.known = known_;
  s.utc = nowUtc(nowMs);
  s.trust = trust();
  s.rtcPresent = present_;
  if (present_) s.rtcReadOk = rtc_.readTime(s.rtcUtc, s.rtcTimeValid, s.rtcOsf);
  s.src = src_;
  s.ntpThisBoot = ntpThisBoot_;
  s.anchored = anchored_;
  s.probeIntervalS = probeMs_ / 1000;
  s.lastNtpUtc = lastNtpUtc_;
  s.lastCorrectionS = lastCorrection_;
  s.rtcErrors = rtcErrors_;
  return s;
}

bool TimeService::readTempCenti(int16_t& centi) { return present_ && rtc_.readTempCenti(centi); }

}  // namespace ytime
