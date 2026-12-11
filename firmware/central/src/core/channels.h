#pragma once
// Sensor channels with permanent ids (D108 docs/SERVER_API_CHANNELS.md, D111 docs/SERVER_API_CHANNELS_V2_DRAFT.md):
// what the board reports to the server as "chd" / "chv". The id never depends on the name, the order of connection
// or the channel's role; the journal source (src) does keep today's code for the channel in today's role (V1, I1,
// ...). Names, "show on the dashboard" and words instead of numbers are set on the board's page. Portable.
#include <stddef.h>
#include <stdint.h>

#include "sensor_config.h"

namespace ysens {

const char* chanName(ChanId id);  // "ina1.v", "t3", ...
char chanType(ChanId id);         // 'v' voltage, 'i' current, 't' temperature, 'h' humidity, 'w' water
// Journal source of a channel now. v1Ina: V1 is read by INA226 #1 (found, system below 48 V).
uint32_t chanSrc(ChanId id, const SensorConfig& c, bool v1Ina);
// Voltage slot (SRC_VOLT + slot) / current slot (SRC_CURRENT + slot) of a voltage / current channel.
uint8_t chanSlot(ChanId id, const SensorConfig& c, bool v1Ina);
// The channel a journal source belongs to now (kChanCount: none, e.g. a slot not read in this role).
ChanId chanOfSrc(uint32_t src, const SensorConfig& c, bool v1Ina);
CurId chanCur(ChanId id);   // current channels only, kCurIds otherwise
bool chanIna(ChanId id);    // INA226 shunt channel (3 decimals, "sh")
uint8_t chanInaN(ChanId id);  // INA226 number of an INA226 channel (voltage or shunt), 0 otherwise
uint8_t chanDecimals(ChanId id);  // of the value: V 2, A 3 (INA226) or 2 (clamp), C and %RH 1, water 0
// Default name (D111 table 4.1): "Voltage 1", "Clamp current 2", "Bilge water", ...; the same on the server.
const char* defaultName(ChanId id);
// The channel at index i of the 3.5.12..3.5.16 order (ym-sens/names), kChanCount past the end.
ChanId chanV1(uint8_t i);

// ---- strings from the board's page (D111 section 4.2) ----
// Valid UTF-8 (no overlong forms, no surrogates), no control characters, 1..maxBytes bytes (minBytes 0: may be
// empty).
bool utf8Ok(const char* s, size_t minBytes, size_t maxBytes);
// Copy of src cut to at most maxBytes on a character boundary (names of 32 bytes into the old 20-byte blocks).
void utf8Cut(char* dst, const char* src, size_t maxBytes);

// Words instead of numbers (D111 section 5). Numeric channel: texts t[0..n-1] with n-1 rising bounds b (milli);
// water: t[0] = dry, t[1] = wet. n = 0: no words.
constexpr size_t kWordLen = 24;  // bytes of UTF-8
constexpr uint8_t kWordsMax = 4;
struct ChannelWords {
  uint8_t n = 0;
  int32_t b[kWordsMax - 1] = {};
  char t[kWordsMax][kWordLen + 1] = {};
  bool operator==(const ChannelWords& o) const;
};
// The value as it goes into "chv": rounded to the channel's decimals, half away from zero (milli).
int32_t roundedMilli(int32_t milli, uint8_t decimals);
// Word for a value now (water: 1000 wet, 0 dry); nullptr without words. The value is rounded as in "chv" first.
const char* wordFor(const ChannelWords& w, char type, int32_t milli, uint8_t decimals);
// nullptr if the words fit the channel (count, rising bounds with no more decimals than the value, texts 1..24
// bytes of UTF-8), else a short English reason.
const char* wordsProblem(const ChannelWords& w, char type, uint8_t decimals);

// Names and words of all channels (3.6.0: ym-sens/nm2 and ym-sens/words). "" = default name (table 4.1).
struct ChannelNames;
struct ChannelLabels {
  char name[kChanCount][kChanNameMax + 1] = {};
  ChannelWords words[kChanCount];

  // ym-sens/nm2: version, count, then per set name: ChanId, length, bytes (no terminator). ym-sens/words: version,
  // count, then per channel with words: ChanId, n, n-1 bounds (i32 LE, milli), n texts (length, bytes).
  static constexpr uint8_t kNamesVersion = 1, kWordsVersion = 1;
  static constexpr size_t kNamesMax = 2 + kChanCount * (2 + kChanNameMax);
  static constexpr size_t kWordsBlobMax = 2 + kChanCount * (2 + (kWordsMax - 1) * 4 + kWordsMax * (1 + kWordLen));
  size_t packNames(uint8_t out[kNamesMax]) const;   // returns the length
  size_t packWords(uint8_t out[kWordsBlobMax]) const;
  // False: unknown version, bad length or a value the page would refuse (then that part stays empty).
  bool unpackNames(const uint8_t* in, size_t len);
  bool unpackWords(const uint8_t* in, size_t len);
  // Return from 3.5.x (D111 section 13.4): a name whose 20-byte cut differs from the old block was changed there;
  // it is taken from the old block (V2..V4 from the v5 block: v5Names[0..2]). True: changed.
  bool takeOldNames(const ChannelNames& old, const char (*v5Names)[kNameLen + 1]);
};

// Optional local names from the 3.5.12 page (ym-sens/names, 20 bytes, the 21 channels of 3.5.x in their old order,
// index i = chanV1(i)). Still written by 3.6.0 (names cut to 20 bytes) for a rollback. The names of V2..V4
// (div2.v..div4.v) live in the v5 block as before; their entries here are not used.
struct ChannelNames {
  static constexpr uint8_t kVersion = 1;
  static constexpr size_t kPackedSize = 1 + kChanCountV1 * (kNameLen + 1);
  char n[kChanCountV1][kNameLen + 1] = {};
  void pack(uint8_t out[kPackedSize]) const;
  bool unpack(const uint8_t* in, size_t len);
  const char* of(ChanId id) const;  // "" for channels 3.5.x does not know
  void set(ChanId id, const char* name);  // cut to 20 bytes; ignored for channels 3.5.x does not know
};

// Out of norm by journal source as the ALARM_* edges in the log say (D111 section 6.1: "chv.o" reflects exactly
// the edges with seq <= lh). Fed every stored record in order; SIM records are ignored. Empty at boot.
struct EdgeSet {
  uint32_t w[8] = {};
  void apply(uint8_t type, uint8_t flags, uint32_t src);
  bool out(uint32_t src) const { return src < 256 && (w[src >> 5] >> (src & 31) & 1); }
  bool any() const;
  void clear();
};

// State of a channel on the board's page (D109): "off", "no signal", "not found", "beyond sensor range",
// "waiting", "alarm", "no voltage" or "found". No signal comes before beyond range: a sensor that stopped answering
// keeps the range flag of its last reading and must show as neutral "no signal", not as a red range fault.
const char* channelState(bool on, bool devFound, bool noSignal, bool rangeOut, bool valid, bool alarm, bool noVolt);

}  // namespace ysens
