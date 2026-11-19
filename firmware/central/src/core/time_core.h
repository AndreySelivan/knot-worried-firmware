#pragma once
// time_svc logic (FIRMWARE_ARCHITECTURE.md section 8), free of hardware and RTOS.
// The caller passes a monotonic millisecond clock (ms since boot) into every call,
// serialises calls, and forwards events to the log through the sink.
#include <stdint.h>

#include "ds3231.h"
#include "event_log.h"
#include "log_types.h"
#include "settings.h"

namespace ytime {

constexpr uint8_t TRUST_NONE = 0, TRUST_MANUAL = 1, TRUST_NTP = 2;  // time trust levels

// Earliest time accepted from any source: firmware build time minus one day (the compiler's
// __DATE__/__TIME__ are local time of the build machine; the day covers any time zone).
// A DS3231 that lost its battery restarts at 2000-01-01, which this rejects.
constexpr uint32_t kBuildMarginS = 86400;
// Parses __DATE__ ("Nov  6 2026") and __TIME__ ("14:05:09"); returns build time - kBuildMarginS,
// or kRtcMinUtc if the strings cannot be parsed.
uint32_t minValidFromBuild(const char* date, const char* time);
constexpr uint32_t kNtpToleranceS = 2;       // NTP corrects the RTC only above this
constexpr uint32_t kRtcReadEveryMs = 60000;  // periodic RTC re-read
constexpr uint32_t kRtcDriftFixS = 2;        // re-read moves the clock only from this difference
constexpr uint32_t kDefaultProbeS = 300;     // retry when the module is missing

// RTC_FAULT values.
constexpr int32_t kFaultOsf = 1;
constexpr int32_t kFaultNoResponse = 2;

enum class SetResult : uint8_t { Ok, Invalid, NtpWins, RtcWriteFailed };

struct TimeStatus {
  bool known;          // system time is set
  uint32_t utc;        // 0 if unknown
  uint8_t trust;
  bool rtcPresent;
  bool rtcReadOk;      // live read for this status succeeded
  bool rtcTimeValid;
  bool rtcOsf;
  uint32_t rtcUtc;
  uint8_t src;         // ym-time/src: 0 never set by us, 1 manual, 2 NTP
  bool ntpThisBoot;
  bool anchored;
  uint32_t probeIntervalS;
  uint32_t lastNtpUtc;
  int32_t lastCorrectionS;
  uint32_t rtcErrors;
};

class TimeService {
 public:
  using Sink = void (*)(void* ctx, const ylog::LogEventInput& ev, const ylog::Stamp& when);

  TimeService(Ds3231& rtc, ysettings::Settings& settings, uint32_t minValidUtc, Sink sink, void* ctx)
      : rtc_(rtc), settings_(settings), minValid_(minValidUtc), sink_(sink), ctx_(ctx) {}

  void setProbeIntervalS(uint32_t s);
  void begin(uint64_t nowMs);
  void tick(uint64_t nowMs);
  // NTP result: utcMs measured at monotonic time atMs.
  void onNtp(uint64_t utcMs, uint64_t atMs, uint64_t nowMs);
  SetResult setByUser(uint32_t utc, uint64_t nowMs);
  // NTP switched off (prototype `ntpoff`): results are ignored and manual setting is allowed again.
  void setNtpEnabled(bool on) { ntpEnabled_ = on; }

  ylog::Stamp stamp(uint64_t nowMs) const;
  uint32_t nowUtc(uint64_t nowMs) const;
  uint64_t nowUtcMs(uint64_t nowMs) const;
  bool known() const { return known_; }
  uint8_t trust() const { return known_ ? trust_ : TRUST_NONE; }
  uint32_t minValidUtc() const { return minValid_; }
  bool rtcPresent() const { return present_; }
  // Bumped whenever the clock base changes; lets the platform update the ESP32 system clock.
  uint32_t baseVersion() const { return baseVersion_; }
  TimeStatus status(uint64_t nowMs);  // reads the RTC live, no events
  bool readTempCenti(int16_t& centi);

 private:
  void setBase(uint64_t utcMs, uint64_t atMs, uint8_t trust);
  void emit(ylog::LogEventInput ev, uint64_t nowMs);
  void anchor(uint64_t nowMs);
  uint8_t srcTrust() const;
  void saveSrc(uint8_t src);
  bool writeRtc(uint32_t utc, uint8_t src);
  void noteOsf(bool osf, uint64_t nowMs);
  void lost(uint64_t nowMs);
  void adoptRtc(uint32_t utc, bool osf, uint64_t nowMs);
  void startupRead(uint64_t nowMs);
  void periodicRead(uint64_t nowMs);
  void appeared(uint64_t nowMs);
  bool readRetry(uint32_t& utc, bool& valid, bool& osf);

  Ds3231& rtc_;
  ysettings::Settings& settings_;
  uint32_t minValid_;
  Sink sink_;
  void* ctx_;

  bool known_ = false;
  uint64_t baseUtcMs_ = 0;
  uint64_t baseMonoMs_ = 0;
  uint8_t trust_ = TRUST_NONE;
  uint32_t baseVersion_ = 0;

  bool present_ = false;
  bool osfLogged_ = false;
  bool anchored_ = false;
  bool ntpThisBoot_ = false;
  bool ntpEnabled_ = true;
  uint8_t src_ = 0;
  uint64_t lastReadMs_ = 0;
  uint64_t lastProbeMs_ = 0;
  uint32_t probeMs_ = kDefaultProbeS * 1000;
  uint32_t lastNtpUtc_ = 0;
  int32_t lastCorrection_ = 0;
  uint32_t rtcErrors_ = 0;
};

}  // namespace ytime
