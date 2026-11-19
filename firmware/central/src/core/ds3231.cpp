#include "ds3231.h"

namespace ytime {

uint8_t bcdToBin(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }
uint8_t binToBcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
bool validBcd(uint8_t v) { return (v & 0x0F) <= 9 && (v >> 4) <= 9; }

// Howard Hinnant's days_from_civil / civil_from_days.
static int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int64_t)doe - 719468;
}

uint32_t civilToUnix(int year, int month, int day, int hour, int minute, int second) {
  int64_t days = daysFromCivil(year, (unsigned)month, (unsigned)day);
  return (uint32_t)(days * 86400 + hour * 3600 + minute * 60 + second);
}

void unixToCivil(uint32_t utc, int& year, int& month, int& day, int& hour, int& minute, int& second) {
  int64_t z = utc / 86400;
  uint32_t rem = utc % 86400;
  hour = (int)(rem / 3600);
  minute = (int)(rem % 3600 / 60);
  second = (int)(rem % 60);
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t y = (int64_t)yoe + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  day = (int)(doy - (153 * mp + 2) / 5 + 1);
  month = (int)(mp < 10 ? mp + 3 : mp - 9);
  year = (int)(y + (month <= 2));
}

static bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static int daysInMonth(int y, int m) {
  static const uint8_t d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m == 2 && leap(y) ? 29 : d[m - 1];
}

bool decodeTime(const uint8_t regs[7], uint32_t& utc) {
  uint8_t sec = regs[0] & 0x7F, min = regs[1] & 0x7F, hr = regs[2];
  uint8_t date = regs[4] & 0x3F, mon = regs[5] & 0x1F, yr = regs[6];
  if (!validBcd(sec) || !validBcd(min) || !validBcd(date) || !validBcd(mon) || !validBcd(yr)) return false;
  int hour;
  if (hr & 0x40) {  // 12 h mode: bit 5 = PM, hours 1..12
    uint8_t h = hr & 0x1F;
    if (!validBcd(h)) return false;
    hour = bcdToBin(h);
    if (hour < 1 || hour > 12) return false;
    hour %= 12;
    if (hr & 0x20) hour += 12;
  } else {
    uint8_t h = hr & 0x3F;
    if (!validBcd(h)) return false;
    hour = bcdToBin(h);
    if (hour > 23) return false;
  }
  int s = bcdToBin(sec), m = bcdToBin(min), d = bcdToBin(date), mo = bcdToBin(mon);
  int year = 2000 + bcdToBin(yr) + ((regs[5] & 0x80) ? 100 : 0);
  if (s > 59 || m > 59 || mo < 1 || mo > 12 || d < 1 || d > daysInMonth(year, mo)) return false;
  if (year > 2099) return false;  // beyond the u32 range we accept
  utc = civilToUnix(year, mo, d, hour, m, s);
  return true;
}

bool encodeTime(uint32_t utc, uint8_t regs[7]) {
  if (utc < kRtcMinUtc || utc > kRtcMaxUtc) return false;
  int y, mo, d, h, mi, s;
  unixToCivil(utc, y, mo, d, h, mi, s);
  uint32_t days = utc / 86400;
  regs[0] = binToBcd((uint8_t)s);
  regs[1] = binToBcd((uint8_t)mi);
  regs[2] = binToBcd((uint8_t)h);                 // 24 h mode
  regs[3] = (uint8_t)((days + 3) % 7 + 1);        // 1 = Monday (1970-01-01 was a Thursday)
  regs[4] = binToBcd((uint8_t)d);
  regs[5] = binToBcd((uint8_t)mo);                // century bit 0: years 2000..2099
  regs[6] = binToBcd((uint8_t)(y - 2000));
  return true;
}

int16_t decodeTempCenti(uint8_t msb, uint8_t lsb) {
  return (int16_t)((int8_t)msb * 100 + (lsb >> 6) * 25);
}

bool Ds3231::readTime(uint32_t& utc, bool& timeValid, bool& osf) {
  uint8_t regs[7], status;
  if (!bus_.read(kRegTime, regs, 7) || !bus_.read(kRegStatus, &status, 1)) return false;
  osf = (status & kStatusOsf) != 0;
  timeValid = decodeTime(regs, utc);
  if (!timeValid) utc = 0;
  return true;
}

bool Ds3231::writeTime(uint32_t utc) {
  uint8_t regs[7], status;
  if (!encodeTime(utc, regs)) return false;
  if (!bus_.write(kRegTime, regs, 7)) return false;
  if (!bus_.read(kRegStatus, &status, 1)) return false;
  status &= (uint8_t)~kStatusOsf;
  if (!bus_.write(kRegStatus, &status, 1)) return false;
  return ensureRunsOnBattery();
}

bool Ds3231::readTempCenti(int16_t& centi) {
  uint8_t t[2];
  if (!bus_.read(kRegTemp, t, 2)) return false;
  centi = decodeTempCenti(t[0], t[1]);
  return true;
}

bool Ds3231::ensureRunsOnBattery() {
  uint8_t ctrl;
  if (!bus_.read(kRegControl, &ctrl, 1)) return false;
  if (!(ctrl & kCtrlEosc)) return true;
  ctrl &= (uint8_t)~kCtrlEosc;
  return bus_.write(kRegControl, &ctrl, 1);
}

}  // namespace ytime
