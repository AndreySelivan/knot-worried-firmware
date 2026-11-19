// time_svc logic and DS3231 codec. FakeRtc emulates the chip's registers on a fake clock.
#include <vector>

#include "core/ds3231.h"
#include "core/time_core.h"
#include "mem_kv_store.h"
#include "test.h"

using namespace ytime;
using namespace ylog;
using ysettings::Key;
using ysettings::Settings;

namespace {

constexpr uint32_t T2026 = 1767225600u;     // 2026-01-01 00:00:00, lower bound in Rig
constexpr uint32_t TNOV = 1762387200u + 86400u * 365;  // some time in late 2026

struct FakeRtc : RtcBus {
  const uint64_t* clockMs;
  bool present = true;
  int failReads = 0;
  bool failWrites = false;
  uint8_t ctrl = 0x1C;
  uint8_t status = 0;
  uint32_t baseUtc = 0;
  uint64_t baseMs = 0;
  bool rawMode = false;
  uint8_t raw[7] = {};
  int timeWrites = 0;

  explicit FakeRtc(const uint64_t* c) : clockMs(c) {}
  void set(uint32_t utc) { baseUtc = utc; baseMs = *clockMs; rawMode = false; }
  uint32_t now() const { return baseUtc + (uint32_t)((*clockMs - baseMs) / 1000); }
  uint8_t reg(uint8_t r) const {
    if (r <= 6) {
      if (rawMode) return raw[r];
      uint8_t t[7];
      if (!encodeTime(now(), t)) return 0xFF;
      return t[r];
    }
    if (r == kRegControl) return ctrl;
    if (r == kRegStatus) return status;
    if (r == 0x11) return 0x19;  // 25.25 C
    if (r == 0x12) return 0x40;
    return 0;
  }
  bool probe() override { return present; }
  bool read(uint8_t r, uint8_t* buf, size_t n) override {
    if (!present) return false;
    if (failReads > 0) { --failReads; return false; }
    for (size_t i = 0; i < n; ++i) buf[i] = reg((uint8_t)(r + i));
    return true;
  }
  bool write(uint8_t r, const uint8_t* buf, size_t n) override {
    if (!present || failWrites) return false;
    if (r == kRegTime && n == 7) {
      uint32_t u = 0;
      if (!decodeTime(buf, u)) return false;
      set(u);
      ++timeWrites;
    } else if (r == kRegStatus) {
      status = buf[0];
    } else if (r == kRegControl) {
      ctrl = buf[0];
    }
    return true;
  }
};

struct Logged {
  LogEventInput ev;
  Stamp st;
};

struct Rig {
  uint64_t ms = 1000;
  MemKvStore kv;
  Settings settings{kv};
  FakeRtc bus{&ms};
  Ds3231 rtc{bus};
  std::vector<Logged> log;
  uint32_t minValid = T2026;  // tests use a fixed bound; the board uses the build time
  TimeService ts{rtc, settings, minValid, &Rig::sink, this};

  Rig() { settings.begin(); }
  static void sink(void* ctx, const LogEventInput& ev, const Stamp& st) {
    static_cast<Rig*>(ctx)->log.push_back({ev, st});
  }
  void advance(uint64_t d) {  // step in 1 s ticks like the supervisor would
    for (uint64_t t = 0; t < d; t += 1000) {
      ms += 1000;
      ts.tick(ms);
    }
  }
  int count(uint8_t type) const {
    int n = 0;
    for (auto& l : log) n += l.ev.type == type;
    return n;
  }
  const Logged* last(uint8_t type) const {
    for (auto it = log.rbegin(); it != log.rend(); ++it)
      if (it->ev.type == type) return &*it;
    return nullptr;
  }
};

}  // namespace

// ---- codec ----

TEST(time_bcd_round_trip) {
  for (int v = 0; v < 100; ++v) CHECK_EQ((int)bcdToBin(binToBcd((uint8_t)v)), v);
  CHECK(validBcd(0x59));
  CHECK(!validBcd(0x1A));
  CHECK(!validBcd(0xA1));
}

TEST(time_civil_known_dates) {
  CHECK_EQ(civilToUnix(2000, 1, 1, 0, 0, 0), 946684800u);
  CHECK_EQ(civilToUnix(2026, 1, 1, 0, 0, 0), T2026);
  CHECK_EQ(civilToUnix(2028, 2, 29, 23, 59, 59), 1835481599u);
  int y, mo, d, h, mi, s;
  unixToCivil(1835481599u, y, mo, d, h, mi, s);
  CHECK(y == 2028 && mo == 2 && d == 29 && h == 23 && mi == 59 && s == 59);
}

TEST(time_encode_decode_round_trip) {
  for (uint32_t u = kRtcMinUtc; u < kRtcMaxUtc - 7919u * 86400u; u += 7919u * 3600u + 37u) {
    uint8_t r[7];
    uint32_t back = 0;
    CHECK(encodeTime(u, r));
    CHECK(decodeTime(r, back));
    CHECK_EQ(back, u);
  }
  uint8_t r[7];
  CHECK(!encodeTime(kRtcMinUtc - 1, r));
  CHECK(!encodeTime(kRtcMaxUtc + 1, r));
  CHECK(encodeTime(civilToUnix(2026, 11, 6, 12, 0, 0), r));
  CHECK_EQ((int)r[3], 5);  // Friday
}

TEST(time_decode_rejects_bad_registers) {
  uint8_t ok[7] = {0x56, 0x34, 0x12, 5, 0x06, 0x11, 0x26};  // 2026-11-06 12:34:56
  uint32_t u = 0;
  CHECK(decodeTime(ok, u));
  CHECK_EQ(u, civilToUnix(2026, 11, 6, 12, 34, 56));
  uint8_t b[7];
  memcpy(b, ok, 7); b[0] = 0x5A; CHECK(!decodeTime(b, u));       // bad BCD seconds
  memcpy(b, ok, 7); b[0] = 0x60; CHECK(!decodeTime(b, u));       // 60 s
  memcpy(b, ok, 7); b[2] = 0x24; CHECK(!decodeTime(b, u));       // 24 h
  memcpy(b, ok, 7); b[4] = 0x30; b[5] = 0x02; CHECK(!decodeTime(b, u));  // Feb 30
  memcpy(b, ok, 7); b[5] = 0x13; CHECK(!decodeTime(b, u));       // month 13
  memcpy(b, ok, 7); b[5] = 0x91; CHECK(!decodeTime(b, u));       // century bit: 2126
  memcpy(b, ok, 7); b[4] = 0x29; b[5] = 0x02; b[6] = 0x27; CHECK(!decodeTime(b, u));  // 2027 not leap
  memcpy(b, ok, 7); b[4] = 0x29; b[5] = 0x02; b[6] = 0x28; CHECK(decodeTime(b, u));   // 2028 leap
}

TEST(time_decode_12h_mode) {
  uint8_t r[7] = {0, 0, 0, 1, 0x01, 0x01, 0x26};
  uint32_t u = 0, midnight = civilToUnix(2026, 1, 1, 0, 0, 0);
  r[2] = 0x40 | 0x12;        CHECK(decodeTime(r, u)); CHECK_EQ(u, midnight);             // 12 AM
  r[2] = 0x40 | 0x20 | 0x12; CHECK(decodeTime(r, u)); CHECK_EQ(u, midnight + 12 * 3600);  // 12 PM
  r[2] = 0x40 | 0x20 | 0x01; CHECK(decodeTime(r, u)); CHECK_EQ(u, midnight + 13 * 3600);  // 1 PM
  r[2] = 0x40 | 0x13;        CHECK(!decodeTime(r, u));                                  // 13 in 12 h mode
}

TEST(time_temperature_decode) {
  CHECK_EQ((int)decodeTempCenti(0x19, 0x40), 2525);
  CHECK_EQ((int)decodeTempCenti(0xF5, 0x80), -1050);
  CHECK_EQ((int)decodeTempCenti(0x00, 0xC0), 75);
}

TEST(time_driver_write_clears_osf_and_eosc) {
  uint64_t ms = 0;
  FakeRtc bus(&ms);
  bus.status = kStatusOsf | 0x08;
  bus.ctrl = kCtrlEosc | 0x1C;
  Ds3231 rtc(bus);
  CHECK(rtc.writeTime(TNOV));
  CHECK_EQ((int)bus.status, 0x08);  // other status bits kept
  CHECK_EQ((int)bus.ctrl, 0x1C);
  uint32_t u = 0;
  bool valid = false, osf = true;
  CHECK(rtc.readTime(u, valid, osf));
  CHECK(valid && !osf);
  CHECK_EQ(u, TNOV);
}

// ---- service: start ----

TEST(time_boot_rtc_ntp_source_gives_trust2_and_anchor) {
  Rig r;
  r.settings.setNum(Key::TimeSource, 2);
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  CHECK(r.ts.known());
  CHECK_EQ((int)r.ts.trust(), (int)TRUST_NTP);
  CHECK_EQ(r.ts.nowUtc(r.ms), TNOV);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);
  CHECK_EQ(r.count(EV_RTC_MISSING), 0);
  const Logged* a = r.last(EV_TIME_ANCHOR);
  CHECK_EQ(getU32(a->ev.data), a->st.utc - a->st.uptimeS);
  CHECK_EQ(a->st.utc, TNOV);
  CHECK_EQ((int)a->st.trust, 2);
}

TEST(time_boot_rtc_never_set_by_us_is_trust0_but_known) {
  Rig r;
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  CHECK(r.ts.known());
  CHECK_EQ((int)r.ts.trust(), 0);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);
}

TEST(time_boot_manual_source_gives_trust1) {
  Rig r;
  r.settings.setNum(Key::TimeSource, 1);
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  CHECK_EQ((int)r.ts.trust(), 1);
}

TEST(time_boot_osf_after_battery_loss_time_unknown) {
  Rig r;
  r.settings.setNum(Key::TimeSource, 2);
  r.bus.set(kRtcMinUtc);  // chip restarted at 2000-01-01
  r.bus.status = kStatusOsf;
  r.ts.begin(r.ms);
  CHECK(!r.ts.known());
  CHECK_EQ(r.ts.stamp(r.ms).utc, 0u);
  CHECK_EQ(r.count(EV_RTC_FAULT), 1);
  CHECK_EQ(r.last(EV_RTC_FAULT)->ev.valueI32(), kFaultOsf);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 0);
}

TEST(time_boot_osf_plausible_time_kept_at_trust0) {
  Rig r;
  r.settings.setNum(Key::TimeSource, 2);
  r.bus.set(TNOV);
  r.bus.status = kStatusOsf;
  r.ts.begin(r.ms);
  CHECK(r.ts.known());
  CHECK_EQ((int)r.ts.trust(), 0);
  CHECK_EQ(r.count(EV_RTC_FAULT), 1);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);
}

TEST(time_boot_clears_eosc_so_clock_runs_on_battery) {
  Rig r;
  r.bus.set(TNOV);
  r.bus.ctrl = kCtrlEosc;
  r.ts.begin(r.ms);
  CHECK_EQ((int)(r.bus.ctrl & kCtrlEosc), 0);
}

TEST(time_boot_garbage_registers_time_unknown) {
  Rig r;
  r.bus.rawMode = true;
  uint8_t g[7] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  memcpy(r.bus.raw, g, 7);
  r.ts.begin(r.ms);
  CHECK(!r.ts.known());
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 0);
}

// ---- service: module missing / lost ----

TEST(time_missing_at_boot_then_detected_by_probe) {
  Rig r;
  r.settings.setNum(Key::TimeSource, 2);
  r.bus.present = false;
  r.ts.setProbeIntervalS(10);
  r.ts.begin(r.ms);
  CHECK_EQ(r.count(EV_RTC_MISSING), 1);
  CHECK(!r.ts.known());
  CHECK_EQ(r.ts.stamp(r.ms).utc, 0u);
  r.advance(9000);
  CHECK_EQ(r.count(EV_RTC_DETECTED), 0);
  r.bus.present = true;
  r.bus.set(TNOV);
  r.advance(1000);
  CHECK_EQ(r.count(EV_RTC_DETECTED), 1);
  CHECK(r.ts.known());
  CHECK_EQ((int)r.ts.trust(), 2);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);
  CHECK_EQ(r.count(EV_RTC_MISSING), 1);  // logged once, not on every probe
}

TEST(time_missing_probe_uses_default_5_min) {
  Rig r;
  r.bus.present = false;
  r.ts.begin(r.ms);
  r.bus.present = true;
  r.bus.set(TNOV);
  r.advance(299000);
  CHECK_EQ(r.count(EV_RTC_DETECTED), 0);
  r.advance(1000);
  CHECK_EQ(r.count(EV_RTC_DETECTED), 1);
}

TEST(time_rtc_lost_during_run_then_back) {
  Rig r;
  r.settings.setNum(Key::TimeSource, 2);
  r.bus.set(TNOV);
  r.ts.setProbeIntervalS(10);
  r.ts.begin(r.ms);
  r.bus.present = false;
  r.advance(60000);
  CHECK_EQ(r.count(EV_RTC_FAULT), 1);
  CHECK_EQ(r.last(EV_RTC_FAULT)->ev.valueI32(), kFaultNoResponse);
  CHECK(!r.ts.rtcPresent());
  CHECK(r.ts.known());  // the running clock carries on
  CHECK_EQ(r.ts.nowUtc(r.ms), TNOV + 60);
  r.advance(30000);
  CHECK_EQ(r.count(EV_RTC_FAULT), 1);  // no repeats while probing
  r.bus.present = true;
  r.advance(10000);
  CHECK_EQ(r.count(EV_RTC_DETECTED), 1);
  CHECK_EQ(r.bus.timeWrites, 0);  // RTC kept time and agrees
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);
}

TEST(time_single_read_glitch_is_retried) {
  Rig r;
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  r.bus.failReads = 1;
  r.advance(60000);
  CHECK_EQ(r.count(EV_RTC_FAULT), 0);
  CHECK(r.ts.rtcPresent());
}

TEST(time_rtc_back_after_ntp_gets_written) {
  Rig r;
  r.bus.present = false;
  r.ts.setProbeIntervalS(10);
  r.ts.begin(r.ms);
  r.ts.onNtp((uint64_t)TNOV * 1000, r.ms, r.ms);
  r.bus.present = true;
  r.bus.set(kRtcMinUtc);
  r.bus.status = kStatusOsf;
  r.advance(10000);
  CHECK_EQ(r.count(EV_RTC_DETECTED), 1);
  CHECK_EQ(r.bus.timeWrites, 1);
  CHECK_EQ(r.bus.now(), TNOV + 10);
  CHECK_EQ((int)(r.bus.status & kStatusOsf), 0);
  CHECK_EQ(r.settings.getNum(Key::TimeSource), 2);
}

// ---- service: periodic re-read ----

TEST(time_periodic_read_fixes_drift_of_2s_or_more) {
  Rig r;
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  r.bus.baseUtc += 1;  // 1 s apart: left alone
  r.advance(60000);
  CHECK_EQ(r.ts.nowUtc(r.ms), TNOV + 60);
  r.bus.baseUtc += 4;  // now 5 s apart
  r.advance(60000);
  CHECK_EQ(r.ts.nowUtc(r.ms), r.bus.now());
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);  // re-reads are not corrections
}

TEST(time_osf_at_runtime_logged_once_and_rtc_repaired) {
  Rig r;
  r.settings.setNum(Key::TimeSource, 2);
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  r.bus.status = kStatusOsf;
  r.bus.set(kRtcMinUtc);
  r.advance(60000);
  CHECK_EQ(r.count(EV_RTC_FAULT), 1);
  CHECK_EQ(r.bus.timeWrites, 1);
  CHECK_EQ(r.bus.now(), TNOV + 60);
  r.advance(120000);
  CHECK_EQ(r.count(EV_RTC_FAULT), 1);
}

// ---- service: NTP ----

TEST(time_ntp_without_rtc_sets_clock_and_logs) {
  Rig r;
  r.bus.present = false;
  r.ts.begin(r.ms);
  r.ts.onNtp((uint64_t)TNOV * 1000 + 500, r.ms, r.ms);
  CHECK(r.ts.known());
  CHECK_EQ((int)r.ts.trust(), 2);
  CHECK_EQ(r.count(EV_TIME_SYNCED), 1);
  CHECK_EQ(r.last(EV_TIME_SYNCED)->ev.valueI32(), 0);  // nothing to compare with
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);
  CHECK_EQ(r.last(EV_TIME_SYNCED)->st.utc, TNOV);
}

TEST(time_ntp_close_to_rtc_no_write_no_event) {
  Rig r;
  r.settings.setNum(Key::TimeSource, 1);
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  r.ts.onNtp((uint64_t)(TNOV + 2) * 1000, r.ms, r.ms);
  CHECK_EQ(r.bus.timeWrites, 0);
  CHECK_EQ(r.count(EV_TIME_SYNCED), 0);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);  // only the boot anchor
  CHECK_EQ((int)r.ts.trust(), 2);
  CHECK_EQ(r.settings.getNum(Key::TimeSource), 2);  // NTP now vouches for the RTC
}

TEST(time_ntp_far_from_rtc_writes_and_logs_correction) {
  Rig r;
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  r.ts.onNtp((uint64_t)(TNOV + 10) * 1000, r.ms, r.ms);
  CHECK_EQ(r.bus.timeWrites, 1);
  CHECK_EQ(r.bus.now(), TNOV + 10);
  CHECK_EQ(r.count(EV_TIME_SYNCED), 1);
  CHECK_EQ(r.last(EV_TIME_SYNCED)->ev.valueI32(), 10);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 2);
  const Logged* a = r.last(EV_TIME_ANCHOR);
  CHECK_EQ(a->st.utc, TNOV + 10);
  CHECK_EQ(getU32(a->ev.data), a->st.utc - a->st.uptimeS);
  CHECK_EQ(r.settings.getNum(Key::TimeSource), 2);
}

TEST(time_ntp_negative_correction) {
  Rig r;
  r.bus.set(TNOV + 100);
  r.ts.begin(r.ms);
  r.ts.onNtp((uint64_t)TNOV * 1000, r.ms, r.ms);
  CHECK_EQ(r.last(EV_TIME_SYNCED)->ev.valueI32(), -100);
}

TEST(time_ntp_clears_osf) {
  Rig r;
  r.bus.set(kRtcMinUtc);
  r.bus.status = kStatusOsf;
  r.ts.begin(r.ms);
  r.ts.onNtp((uint64_t)TNOV * 1000, r.ms, r.ms);
  CHECK_EQ((int)(r.bus.status & kStatusOsf), 0);
  CHECK_EQ(r.bus.now(), TNOV);
  CHECK_EQ(r.count(EV_TIME_SYNCED), 1);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);  // first time this boot
}

TEST(time_ntp_result_processed_later_accounts_for_delay) {
  Rig r;
  r.bus.present = false;
  r.ts.begin(r.ms);
  uint64_t at = r.ms;
  r.ms += 1500;
  r.ts.onNtp((uint64_t)TNOV * 1000, at, r.ms);
  CHECK_EQ(r.ts.nowUtcMs(r.ms), (uint64_t)TNOV * 1000 + 1500);
}

TEST(time_ntp_rejects_implausible_time) {
  Rig r;
  r.bus.present = false;
  r.ts.begin(r.ms);
  r.ts.onNtp((uint64_t)(T2026 - 1) * 1000, r.ms, r.ms);
  CHECK(!r.ts.known());
  CHECK_EQ(r.count(EV_TIME_SYNCED), 0);
}

// ---- service: manual ----

TEST(time_manual_set_writes_rtc_and_logs_old_time) {
  Rig r;
  r.bus.set(TNOV);
  r.bus.status = kStatusOsf;
  r.ts.begin(r.ms);
  uint32_t before = r.ts.nowUtc(r.ms);
  CHECK(r.ts.setByUser(TNOV + 3600, r.ms) == SetResult::Ok);
  CHECK_EQ((int)r.ts.trust(), 1);
  CHECK_EQ(r.bus.now(), TNOV + 3600);
  CHECK_EQ((int)(r.bus.status & kStatusOsf), 0);
  CHECK_EQ(r.settings.getNum(Key::TimeSource), 1);
  const Logged* e = r.last(EV_TIME_SET_BY_USER);
  CHECK(e != nullptr);
  CHECK_EQ(e->st.utc, TNOV + 3600);
  CHECK_EQ(getU32(e->ev.data), before);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 2);
}

TEST(time_manual_set_when_unknown_logs_old_zero) {
  Rig r;
  r.bus.present = false;
  r.ts.begin(r.ms);
  CHECK(r.ts.setByUser(TNOV, r.ms) == SetResult::Ok);
  CHECK_EQ(getU32(r.last(EV_TIME_SET_BY_USER)->ev.data), 0u);
  CHECK_EQ((int)r.ts.trust(), 1);
  CHECK_EQ(r.count(EV_TIME_ANCHOR), 1);
  CHECK_EQ(r.settings.getNum(Key::TimeSource), 0);  // no RTC: nothing stored
}

TEST(time_manual_refused_after_ntp_and_out_of_range) {
  Rig r;
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  CHECK(r.ts.setByUser(T2026 - 1, r.ms) == SetResult::Invalid);
  CHECK(r.ts.setByUser(kRtcMaxUtc + 1, r.ms) == SetResult::Invalid);
  r.ts.onNtp((uint64_t)TNOV * 1000, r.ms, r.ms);
  CHECK(r.ts.setByUser(TNOV + 50, r.ms) == SetResult::NtpWins);
  CHECK_EQ(r.count(EV_TIME_SET_BY_USER), 0);
  CHECK_EQ((int)r.ts.trust(), 2);
}

TEST(time_manual_rtc_write_failure_reported) {
  Rig r;
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  r.bus.failWrites = true;
  CHECK(r.ts.setByUser(TNOV + 10, r.ms) == SetResult::RtcWriteFailed);
  CHECK_EQ(r.ts.nowUtc(r.ms), TNOV + 10);  // system clock still set
}

TEST(time_stamp_uptime_and_trust_follow_clock) {
  Rig r;
  r.bus.present = false;
  r.ts.begin(r.ms);
  Stamp s = r.ts.stamp(r.ms);
  CHECK_EQ(s.utc, 0u);
  CHECK_EQ((int)s.trust, 0);
  CHECK_EQ(s.uptimeS, 1u);
  r.ts.setByUser(TNOV, r.ms);
  r.ms += 2500;
  s = r.ts.stamp(r.ms);
  CHECK_EQ(s.utc, TNOV + 2);
  CHECK_EQ((int)s.trust, 1);
  CHECK_EQ(s.uptimeS, 3u);
}

// ---- lower bound from the build date ----

TEST(time_min_valid_from_build_strings) {
  // Build at 2026-11-06 14:05:09 (local) -> bound one day earlier.
  CHECK_EQ(minValidFromBuild("Nov  6 2026", "14:05:09"), civilToUnix(2026, 11, 5, 14, 5, 9));
  CHECK_EQ(minValidFromBuild("Jan  1 2027", "00:00:00"), civilToUnix(2026, 12, 31, 0, 0, 0));
  CHECK_EQ(minValidFromBuild("Dec 31 2030", "23:59:59"), civilToUnix(2030, 12, 30, 23, 59, 59));
  // Unparseable strings fall back to the clock's own range.
  CHECK_EQ(minValidFromBuild("Foo  6 2026", "14:05:09"), kRtcMinUtc);
  CHECK_EQ(minValidFromBuild("Nov  6 2026", "1405:09"), kRtcMinUtc);
  CHECK_EQ(minValidFromBuild("Nov 32 2026", "14:05:09"), kRtcMinUtc);
  CHECK_EQ(minValidFromBuild(nullptr, "14:05:09"), kRtcMinUtc);
  // The compiler's own strings parse.
  CHECK(minValidFromBuild(__DATE__, __TIME__) > kRtcMinUtc);
}

TEST(time_bound_from_build_rejects_older_time_everywhere) {
  uint64_t ms = 1000;
  MemKvStore kv;
  Settings settings{kv};
  settings.begin();
  FakeRtc bus{&ms};
  Ds3231 rtc{bus};
  std::vector<Logged> log;
  uint32_t bound = minValidFromBuild("Nov  6 2027", "12:00:00");  // build in late 2027
  auto sink = +[](void* c, const LogEventInput& e, const Stamp& st) {
    static_cast<std::vector<Logged>*>(c)->push_back({e, st});
  };
  TimeService ts{rtc, settings, bound, sink, &log};
  CHECK_EQ(ts.minValidUtc(), bound);
  bus.set(bound - 3600);  // RTC an hour before the bound: not trusted as a time
  ts.begin(ms);
  CHECK(!ts.known());
  ts.onNtp((uint64_t)(bound - 10) * 1000, ms, ms);
  CHECK(!ts.known());
  CHECK(ts.setByUser(bound - 1, ms) == SetResult::Invalid);
  CHECK(ts.setByUser(bound, ms) == SetResult::Ok);
  CHECK_EQ(bus.now(), bound);
  CHECK(!log.empty() && log.back().ev.type == EV_TIME_ANCHOR);
}

TEST(time_ntp_off_allows_manual_and_ignores_results) {
  Rig r;
  r.bus.set(TNOV);
  r.ts.begin(r.ms);
  r.ts.onNtp((uint64_t)TNOV * 1000, r.ms, r.ms);
  CHECK(r.ts.setByUser(TNOV + 3600, r.ms) == SetResult::NtpWins);
  r.ts.setNtpEnabled(false);
  CHECK(r.ts.setByUser(TNOV + 3600, r.ms) == SetResult::Ok);
  CHECK_EQ((int)r.ts.trust(), 1);
  r.ts.onNtp((uint64_t)TNOV * 1000, r.ms, r.ms);  // ignored while off
  CHECK_EQ((int)r.ts.trust(), 1);
  CHECK_EQ(r.bus.now(), TNOV + 3600);
  r.ts.setNtpEnabled(true);
  r.ts.onNtp((uint64_t)TNOV * 1000, r.ms, r.ms);
  CHECK_EQ((int)r.ts.trust(), 2);
  CHECK_EQ(r.last(EV_TIME_SYNCED)->ev.valueI32(), -3600);
  CHECK(r.ts.setByUser(TNOV + 60, r.ms) == SetResult::NtpWins);
}
