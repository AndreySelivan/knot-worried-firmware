#include "channels.h"

#include <stdio.h>
#include <string.h>

#include "log_types.h"

namespace ysens {

const char* chanName(ChanId id) {
  static const char* const kNames[kChanCount] = {
      "ina1.v", "ina1.i", "ina2.v", "ina2.i", "ina3.v", "ina3.i", "ina4.v", "ina4.i",
      "div1.v", "div2.v", "div3.v", "div4.v", "clamp1.i", "clamp2.i",
      "t1", "t2", "t3", "t4", "t5", "t6", "t7", "t8", "sht1.t", "sht1.h", "w1"};
  return id < kChanCount ? kNames[id] : "";
}

const char* defaultName(ChanId id) {
  static const char* const kNames[kChanCount] = {
      "Voltage 1", "Current 1", "Voltage 2", "Current 2", "Voltage 3", "Current 3", "Voltage 4", "Current 4",
      "Divider voltage 1", "Divider voltage 2", "Divider voltage 3", "Divider voltage 4",
      "Clamp current 1", "Clamp current 2",
      "Temperature 1", "Temperature 2", "Temperature 3", "Temperature 4",
      "Temperature 5", "Temperature 6", "Temperature 7", "Temperature 8",
      "Enclosure temperature", "Humidity", "Bilge water"};
  return id < kChanCount ? kNames[id] : "";
}

ChanId chanV1(uint8_t i) {
  static const ChanId kOld[kChanCountV1] = {
      CH_INA1_V, CH_INA1_I, CH_INA2_V, CH_INA2_I, CH_DIV1_V, CH_DIV2_V, CH_DIV3_V, CH_DIV4_V, CH_CLAMP1_I, CH_CLAMP2_I,
      CH_T1, (ChanId)(CH_T1 + 1), (ChanId)(CH_T1 + 2), (ChanId)(CH_T1 + 3), (ChanId)(CH_T1 + 4), (ChanId)(CH_T1 + 5),
      (ChanId)(CH_T1 + 6), CH_T8, CH_SHT_T, CH_SHT_H, CH_W1};
  return i < kChanCountV1 ? kOld[i] : kChanCount;
}

char chanType(ChanId id) {
  if (kChanCurrents & chBit(id)) return 'i';
  if (id == CH_SHT_H) return 'h';
  if (id == CH_W1) return 'w';
  return id >= CH_T1 && id <= CH_SHT_T ? 't' : 'v';
}

CurId chanCur(ChanId id) {
  for (uint8_t k = 0; k < kCurIds; ++k)
    if (chanOfCur(k) == id) return (CurId)k;
  return kCurIds;
}

uint8_t chanInaN(ChanId id) { return id <= CH_INA4_I ? (uint8_t)(id / 2 + 1) : 0; }

bool chanIna(ChanId id) { return chanInaN(id) && chanType(id) == 'i'; }

uint8_t chanDecimals(ChanId id) {
  char t = chanType(id);
  return t == 'v' ? 2 : t == 'i' ? (chanIna(id) ? 3 : 2) : t == 'w' ? 0 : 1;
}

uint8_t chanSlot(ChanId id, const SensorConfig& c, bool v1Ina) {
  switch (id) {
    case CH_INA1_V: return v1Ina ? 0 : kVsInaFirst;
    case CH_INA2_V: case CH_INA3_V: case CH_INA4_V: return (uint8_t)(kVsInaFirst + chanInaN(id) - 1);
    case CH_DIV1_V: return v1Ina ? kVsDiv1 : 0;
    case CH_DIV2_V: case CH_DIV3_V: case CH_DIV4_V: return (uint8_t)(id - CH_DIV1_V);
    default: {
      CurId k = chanCur(id);
      return k == kCurIds ? 0 : slotOfCur(k, c);
    }
  }
}

uint32_t chanSrc(ChanId id, const SensorConfig& c, bool v1Ina) {
  using namespace ylog;
  char t = chanType(id);
  if (t == 'v') return SRC_VOLT + chanSlot(id, c, v1Ina);
  if (t == 'i') return SRC_CURRENT + chanSlot(id, c, v1Ina);
  if (id >= CH_T1 && id <= CH_T8) return SRC_TEMP + (id - CH_T1);
  if (id == CH_SHT_T) return SRC_SHT_TEMP;
  if (id == CH_SHT_H) return SRC_HUMIDITY;
  return SRC_WATER;
}

ChanId chanOfSrc(uint32_t src, const SensorConfig& c, bool v1Ina) {
  using namespace ylog;
  if (src >= SRC_VOLT && src < SRC_VOLT + kVoltSlots) {
    uint8_t s = (uint8_t)(src - SRC_VOLT);
    if (s == 0) return v1Ina ? CH_INA1_V : CH_DIV1_V;
    if (s < kVoltChannels) return (ChanId)(CH_DIV1_V + s);
    if (s == kVsInaFirst) return v1Ina ? kChanCount : CH_INA1_V;
    if (s < kVsDiv1) return (ChanId)(CH_INA1_V + 2 * (s - kVsInaFirst));
    return v1Ina ? CH_DIV1_V : kChanCount;
  }
  if (src >= SRC_CURRENT && src < SRC_CURRENT + kCurrentSlots) return chanOfCur(curOfSlot((uint8_t)(src - SRC_CURRENT), c));
  if (src >= SRC_TEMP && src < SRC_TEMP + kMaxTemps) return (ChanId)(CH_T1 + (src - SRC_TEMP));
  if (src == SRC_SHT_TEMP) return CH_SHT_T;
  if (src == SRC_HUMIDITY) return CH_SHT_H;
  if (src == SRC_WATER) return CH_W1;
  return kChanCount;
}

// ---------- strings ----------

namespace {
// Length of the UTF-8 character at p (1..4), 0 if broken, overlong, a surrogate or above U+10FFFF.
size_t utf8Char(const unsigned char* p) {
  unsigned char c = p[0];
  if (c < 0x80) return 1;
  size_t n = c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
  if (!n) return 0;
  for (size_t k = 1; k < n; ++k)
    if ((p[k] & 0xC0) != 0x80) return 0;
  if (c == 0xE0 && p[1] < 0xA0) return 0;   // overlong
  if (c == 0xED && p[1] >= 0xA0) return 0;  // surrogates
  if (c == 0xF0 && p[1] < 0x90) return 0;   // overlong
  if (c == 0xF4 && p[1] >= 0x90) return 0;  // above U+10FFFF
  return n;
}
}  // namespace

bool utf8Ok(const char* s, size_t minBytes, size_t maxBytes) {
  size_t len = strlen(s);
  if (len < minBytes || len > maxBytes) return false;
  const unsigned char* p = (const unsigned char*)s;
  while (*p) {
    if (*p < 0x20 || *p == 0x7F) return false;
    if (p[0] == 0xC2 && p[1] >= 0x80 && p[1] <= 0x9F) return false;  // C1 controls
    size_t n = utf8Char(p);
    if (!n) return false;
    p += n;
  }
  return true;
}

void utf8Cut(char* dst, const char* src, size_t maxBytes) {
  size_t len = strlen(src);
  if (len > maxBytes) {
    len = maxBytes;
    while (len && ((unsigned char)src[len] & 0xC0) == 0x80) --len;  // do not split a character
  }
  memmove(dst, src, len);
  dst[len] = 0;
}

bool ChannelWords::operator==(const ChannelWords& o) const {
  if (n != o.n) return false;
  for (uint8_t i = 0; i < n && i < kWordsMax; ++i) {
    if (strcmp(t[i], o.t[i]) != 0) return false;
    if (i + 1 < n && b[i] != o.b[i]) return false;
  }
  return true;
}

int32_t roundedMilli(int32_t milli, uint8_t decimals) {
  int32_t unit = decimals >= 3 ? 1 : decimals == 2 ? 10 : decimals == 1 ? 100 : 1000;
  int64_t v = milli < 0 ? -(int64_t)milli : milli;
  v = (v + unit / 2) / unit * unit;
  return (int32_t)(milli < 0 ? -v : v);
}

const char* wordFor(const ChannelWords& w, char type, int32_t milli, uint8_t decimals) {
  if (!w.n || w.n > kWordsMax) return nullptr;
  if (type == 'w') return w.n == 2 ? w.t[milli ? 1 : 0] : nullptr;
  int32_t v = roundedMilli(milli, decimals);
  uint8_t k = 0;
  for (uint8_t i = 0; i + 1 < w.n; ++i)
    if (v >= w.b[i]) ++k;
  return w.t[k];
}

const char* wordsProblem(const ChannelWords& w, char type, uint8_t decimals) {
  if (!w.n) return nullptr;
  if (type == 'w') {
    if (w.n != 2) return "water: words for dry and wet";
  } else if (w.n < 2 || w.n > kWordsMax) {
    return "words: 2 to 4 texts";
  }
  for (uint8_t i = 0; i < w.n; ++i)
    if (!utf8Ok(w.t[i], 1, kWordLen)) return "word text must be 1..24 bytes of UTF-8 without control characters";
  if (type == 'w') return nullptr;
  int32_t unit = decimals >= 3 ? 1 : decimals == 2 ? 10 : decimals == 1 ? 100 : 1000;
  for (uint8_t i = 0; i + 1 < w.n; ++i) {
    if (w.b[i] % unit) return "word bounds: no more decimals than the value";
    if (i && w.b[i] <= w.b[i - 1]) return "word bounds must rise";
  }
  return nullptr;
}

// ---------- old names block ----------

namespace {
int v1Index(ChanId id) {
  for (uint8_t i = 0; i < kChanCountV1; ++i)
    if (chanV1(i) == id) return i;
  return -1;
}
}  // namespace

void ChannelNames::pack(uint8_t out[kPackedSize]) const {
  out[0] = kVersion;
  for (size_t i = 0; i < kChanCountV1; ++i) {
    memset(out + 1 + i * (kNameLen + 1), 0, kNameLen + 1);
    strncpy((char*)out + 1 + i * (kNameLen + 1), n[i], kNameLen);
  }
}

bool ChannelNames::unpack(const uint8_t* in, size_t len) {
  if (len != kPackedSize || in[0] != kVersion) return false;
  for (size_t i = 0; i < kChanCountV1; ++i) {
    memcpy(n[i], in + 1 + i * (kNameLen + 1), kNameLen + 1);
    n[i][kNameLen] = 0;
  }
  return true;
}

const char* ChannelNames::of(ChanId id) const {
  int i = v1Index(id);
  return i < 0 ? "" : n[i];
}

void ChannelNames::set(ChanId id, const char* name) {
  int i = v1Index(id);
  if (i >= 0) utf8Cut(n[i], name, kNameLen);
}

// ---------- edges in the log ----------

void EdgeSet::apply(uint8_t type, uint8_t flags, uint32_t src) {
  using namespace ylog;
  if ((flags & LF_SIM) || src >= 256) return;
  if (type == EV_ALARM_RAISED) w[src >> 5] |= 1UL << (src & 31);
  else if (type == EV_ALARM_CLEARED) w[src >> 5] &= ~(1UL << (src & 31));
}

bool EdgeSet::any() const {
  for (uint32_t x : w)
    if (x) return true;
  return false;
}

void EdgeSet::clear() { memset(w, 0, sizeof(w)); }

const char* channelState(bool on, bool devFound, bool noSignal, bool rangeOut, bool valid, bool alarm, bool noVolt) {
  if (!on) return "off";
  if (noSignal) return devFound ? "no signal" : "not found";
  if (!devFound) return "not found";
  if (rangeOut) return "beyond sensor range";
  if (!valid) return "waiting";
  if (alarm) return "alarm";
  if (noVolt) return "no voltage";
  return "found";
}

}  // namespace ysens

namespace ysens {

size_t ChannelLabels::packNames(uint8_t out[kNamesMax]) const {
  size_t o = 2;
  uint8_t count = 0;
  for (uint8_t i = 0; i < kChanCount; ++i) {
    size_t n = strnlen(name[i], kChanNameMax);
    if (!n) continue;
    out[o++] = i;
    out[o++] = (uint8_t)n;
    memcpy(out + o, name[i], n);
    o += n;
    ++count;
  }
  out[0] = kNamesVersion;
  out[1] = count;
  return o;
}

bool ChannelLabels::unpackNames(const uint8_t* in, size_t len) {
  if (len < 2 || in[0] != kNamesVersion) return false;
  char nm[kChanCount][kChanNameMax + 1] = {};
  size_t o = 2;
  for (uint8_t k = 0; k < in[1]; ++k) {
    if (o + 2 > len) return false;
    uint8_t id = in[o], n = in[o + 1];
    o += 2;
    if (id >= kChanCount || !n || n > kChanNameMax || o + n > len || nm[id][0]) return false;
    memcpy(nm[id], in + o, n);
    o += n;
    if (!utf8Ok(nm[id], 1, kChanNameMax)) return false;
  }
  if (o != len) return false;
  memcpy(name, nm, sizeof(name));
  return true;
}

size_t ChannelLabels::packWords(uint8_t out[kWordsBlobMax]) const {
  size_t o = 2;
  uint8_t count = 0;
  for (uint8_t i = 0; i < kChanCount; ++i) {
    const ChannelWords& w = words[i];
    if (!w.n) continue;
    out[o++] = i;
    out[o++] = w.n;
    for (uint8_t j = 0; j + 1 < w.n; ++j) {
      uint32_t v = (uint32_t)w.b[j];
      for (int k = 0; k < 4; ++k) out[o++] = (uint8_t)(v >> (8 * k));
    }
    for (uint8_t j = 0; j < w.n; ++j) {
      size_t n = strnlen(w.t[j], kWordLen);
      out[o++] = (uint8_t)n;
      memcpy(out + o, w.t[j], n);
      o += n;
    }
    ++count;
  }
  out[0] = kWordsVersion;
  out[1] = count;
  return o;
}

bool ChannelLabels::unpackWords(const uint8_t* in, size_t len) {
  if (len < 2 || in[0] != kWordsVersion) return false;
  static ChannelWords ws[kChanCount];  // callers: the sensors task at start, under its lock afterwards
  for (ChannelWords& w : ws) w = ChannelWords();
  size_t o = 2;
  for (uint8_t k = 0; k < in[1]; ++k) {
    if (o + 2 > len) return false;
    uint8_t id = in[o], n = in[o + 1];
    o += 2;
    if (id >= kChanCount || n < 2 || n > kWordsMax || ws[id].n) return false;
    ChannelWords& w = ws[id];
    w.n = n;
    for (uint8_t j = 0; j + 1 < n; ++j) {
      if (o + 4 > len) return false;
      w.b[j] = (int32_t)((uint32_t)in[o] | (uint32_t)in[o + 1] << 8 | (uint32_t)in[o + 2] << 16 | (uint32_t)in[o + 3] << 24);
      o += 4;
    }
    for (uint8_t j = 0; j < n; ++j) {
      if (o + 1 > len) return false;
      uint8_t t = in[o++];
      if (t > kWordLen || o + t > len) return false;
      memcpy(w.t[j], in + o, t);
      w.t[j][t] = 0;
      o += t;
    }
    if (wordsProblem(w, chanType((ChanId)id), chanDecimals((ChanId)id))) return false;
  }
  if (o != len) return false;
  for (uint8_t i = 0; i < kChanCount; ++i) words[i] = ws[i];
  return true;
}

bool ChannelLabels::takeOldNames(const ChannelNames& old, const char (*v5Names)[kNameLen + 1]) {
  bool changed = false;
  for (uint8_t i = 0; i < kChanCount; ++i) {
    ChanId id = (ChanId)i;
    if (!name[i][0]) continue;  // no name of 3.6.0: the old one is shown anyway
    bool v5 = id > CH_DIV1_V && id <= CH_DIV4_V;
    if (!v5 && v1Index(id) < 0) continue;   // a channel 3.5.x does not know (INA226 #3 / #4)
    const char* o = v5 ? v5Names[id - CH_DIV1_V - 1] : old.of(id);
    char cut[kNameLen + 1];
    utf8Cut(cut, name[i], kNameLen);
    if (strcmp(cut, o) == 0) continue;
    snprintf(name[i], sizeof(name[i]), "%s", o);
    changed = true;
  }
  return changed;
}

}  // namespace ysens
