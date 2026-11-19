#pragma once
// DS3231 real-time clock: register codec and a small driver over an I2C interface.
// Portable: no Arduino or ESP-IDF headers (also built by host tests).
// Registers: 0x00..0x06 time (BCD), 0x0E control, 0x0F status (bit 7 OSF), 0x11..0x12 temperature.
#include <stddef.h>
#include <stdint.h>

namespace ytime {

// The only thing the driver needs from the hardware: register reads and writes at one address.
class RtcBus {
 public:
  virtual ~RtcBus() = default;
  virtual bool probe() = 0;                                          // device ACKs its address
  virtual bool read(uint8_t reg, uint8_t* buf, size_t n) = 0;
  virtual bool write(uint8_t reg, const uint8_t* buf, size_t n) = 0;
};

constexpr uint8_t kDs3231Addr = 0x68;
constexpr uint8_t kRegTime = 0x00;
constexpr uint8_t kRegControl = 0x0E;
constexpr uint8_t kRegStatus = 0x0F;
constexpr uint8_t kRegTemp = 0x11;
constexpr uint8_t kCtrlEosc = 0x80;   // 1 = oscillator stops on battery
constexpr uint8_t kStatusOsf = 0x80;  // 1 = oscillator stopped since OSF was last cleared

// Range the clock can hold: 2000-01-01 .. 2099-12-31 23:59:59 UTC.
constexpr uint32_t kRtcMinUtc = 946684800u;
constexpr uint32_t kRtcMaxUtc = 4102444799u;

uint8_t bcdToBin(uint8_t v);
uint8_t binToBcd(uint8_t v);
bool validBcd(uint8_t v);

// Civil date <-> Unix seconds (UTC, proleptic Gregorian).
uint32_t civilToUnix(int year, int month, int day, int hour, int minute, int second);
void unixToCivil(uint32_t utc, int& year, int& month, int& day, int& hour, int& minute, int& second);

// Decode registers 0x00..0x06. Handles 12/24 h mode and the century bit. False on bad BCD or ranges.
bool decodeTime(const uint8_t regs[7], uint32_t& utc);
// Encode to 24 h mode registers 0x00..0x06. False outside kRtcMinUtc..kRtcMaxUtc.
bool encodeTime(uint32_t utc, uint8_t regs[7]);
// Temperature registers 0x11, 0x12 -> hundredths of a degree C (0.25 C steps).
int16_t decodeTempCenti(uint8_t msb, uint8_t lsb);

class Ds3231 {
 public:
  explicit Ds3231(RtcBus& bus) : bus_(bus) {}
  bool probe() { return bus_.probe(); }
  // Reads time and OSF in one go. timeValid = registers decoded fine. False = bus error.
  bool readTime(uint32_t& utc, bool& timeValid, bool& osf);
  // Writes the time, then clears OSF and makes sure the oscillator runs on battery.
  bool writeTime(uint32_t utc);
  bool readTempCenti(int16_t& centi);
  // Clears EOSC if set, so the clock keeps running on the battery. False = bus error.
  bool ensureRunsOnBattery();

 private:
  RtcBus& bus_;
};

}  // namespace ytime
