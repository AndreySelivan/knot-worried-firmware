// Channels v2 (D111, docs/SERVER_API_CHANNELS_V2_DRAFT.md): priority, normal range edges in the log, life sign,
// default names, words instead of numbers, "chd" v2 / v1 and "chv" with "o" (check examples of section 11).
#include <cstring>
#include <string>
#include <vector>

#include "core/channel_snapshot.h"
#include "core/channels.h"
#include "core/log_types.h"
#include "core/sensor_engine.h"
#include "core/sim_source.h"
#include "core/sync_client.h"
#include "test.h"

using namespace ysens;
using namespace ylog;
using ysync::ChannelEntry;
using ysync::ChannelsSnapshot;
using ysync::chanRev;
using ysync::chdArray;
using ysync::chvJson;

namespace {

uint64_t g_now = 0;  // time of the engine call, stamped on each record

struct Rec {
  LogEventInput ev;
  uint64_t ms;
};
struct Log2 {
  std::vector<Rec> r;
  static void sink(void* ctx, const LogEventInput& e) { static_cast<Log2*>(ctx)->r.push_back({e, g_now}); }
  size_t count(uint8_t type) const {
    size_t n = 0;
    for (auto& x : r) n += x.ev.type == type;
    return n;
  }
  const LogEventInput* last(uint8_t type) const {
    for (auto it = r.rbegin(); it != r.rend(); ++it)
      if (it->ev.type == type) return &it->ev;
    return nullptr;
  }
  uint64_t lastMs() const { return r.empty() ? 0 : r.back().ms; }
  size_t edges() const { return count(EV_ALARM_RAISED) + count(EV_ALARM_CLEARED); }
};

int32_t uvMv(int32_t mv) { return (int32_t)((int64_t)mv * 1000 / kVoltageDivider); }

void volt(SensorEngine& e, int32_t mv, uint64_t from, uint64_t to, Log2* tickLog = nullptr) {
  for (uint64_t t = from; t < to; t += 1000) {
    g_now = t;
    e.voltage(0, uvMv(mv), t);
    if (tickLog) e.tick(t, tickLog->lastMs());
  }
}
void idle(SensorEngine& e, Log2& l, uint64_t from, uint64_t to) {
  for (uint64_t t = from; t < to; t += 1000) {
    g_now = t;
    e.tick(t, l.lastMs());
  }
}

// The three channels of example 11.1 as the board's settings give them.
struct Ex111 {
  SensorConfig v5;
  ChannelConfig cc;
  ChannelLabels labels;
  Ex111() {
    v5.current1Src = kCurSrcIna;  // pump 1 = INA226 #1 shunt (10 mOhm): src 33
    v5.volt[0].lowMv = 11800;
    v5.volt[0].highMv = 15000;
    cc = ChannelConfig::fromV5(v5);
    cc.main = CUR_INA1;
    cc.prio = chBit(CH_INA1_V) | chBit(CH_INA1_I) | chBit(CH_W1);
    cc.hasLo = chBit(CH_INA1_V);
    cc.hasHi = chBit(CH_INA1_V) | chBit(CH_INA1_I);
    cc.cur[CUR_INA1].hiMa = 8000;
    cc.pump[CUR_INA1].onMa = 1000;
    cc.pump[CUR_INA1].offMa = 600;
    std::strcpy(labels.name[CH_INA1_V], "Аккумулятор");
    ChannelWords& w = labels.words[CH_INA1_V];
    w.n = 3;
    w.b[0] = 11800;
    w.b[1] = 12200;
    std::strcpy(w.t[0], "Разряжен");
    std::strcpy(w.t[1], "Внимание");
    std::strcpy(w.t[2], "Норма");
    std::strcpy(labels.name[CH_INA1_I], "Трюмная помпа");
    std::strcpy(labels.name[CH_W1], "Трюм");
    ChannelWords& ww = labels.words[CH_W1];
    ww.n = 2;
    std::strcpy(ww.t[0], "Сухо");
    std::strcpy(ww.t[1], "Вода!");
  }
  ChannelsSnapshot snap() const {
    ChannelsSnapshot s;
    for (ChanId id : {CH_INA1_V, CH_INA1_I, CH_W1}) describeChannel(id, v5, cc, &labels, true, false, s.e[s.n++]);
    return s;
  }
};

void setValues(ChannelsSnapshot& s, std::vector<int> valid, std::vector<int32_t> v, uint32_t outMask) {
  for (uint8_t i = 0; i < s.n; ++i) {
    s.e[i].valid = valid[i];
    s.e[i].value = v[i];
    s.e[i].out = outMask >> i & 1;
  }
}

}  // namespace

// ---------- section 11: "chd" texts and revisions ----------

TEST(chd_v2_example_11_1_rev_38c4_d111) {
  Ex111 x;
  ChannelsSnapshot s = x.snap();
  const std::string want =
      "[{\"id\":\"ina1.v\",\"t\":\"v\",\"src\":17,\"p\":1,\"lo\":11.8,\"hi\":15,\"n\":\"Аккумулятор\","
      "\"x\":[\"Разряжен\",11.8,\"Внимание\",12.2,\"Норма\"]},"
      "{\"id\":\"ina1.i\",\"t\":\"i\",\"src\":33,\"sh\":10,\"p\":1,\"hi\":8,\"on\":1,\"off\":0.6,\"n\":\"Трюмная помпа\"},"
      "{\"id\":\"w1\",\"t\":\"w\",\"src\":81,\"p\":1,\"n\":\"Трюм\",\"x\":[\"Сухо\",\"Вода!\"]}]";
  std::string arr = chdArray(s, 2);
  CHECK(arr == want);
  CHECK(chanRev(arr) == "38c4");
  // chv rows of table 11.1, with "o".
  setValues(s, {1, 1, 1}, {12840, 0, 0}, 0);
  CHECK(chvJson(s, "38c4", 2) == "{\"r\":\"38c4\",\"v\":[12.84,0.000,\"dry\"],\"o\":0}");
  setValues(s, {1, 1, 1}, {11620, 0, 0}, 1);
  CHECK(chvJson(s, "38c4", 2) == "{\"r\":\"38c4\",\"v\":[11.62,0.000,\"dry\"],\"o\":1}");
  setValues(s, {1, 1, 1}, {12190, 9120, 1000}, 6);
  CHECK(chvJson(s, "38c4", 2) == "{\"r\":\"38c4\",\"v\":[12.19,9.120,\"wet\"],\"o\":6}");
  setValues(s, {0, 0, 1}, {0, 0, 0}, 0);
  CHECK(chvJson(s, "38c4", 2) == "{\"r\":\"38c4\",\"v\":[null,null,\"dry\"],\"o\":0}");
  // Words of ina1.v on the value as it goes into chv.
  const ChannelWords& w = x.labels.words[CH_INA1_V];
  CHECK(std::string(wordFor(w, 'v', 11790, 2)) == "Разряжен");
  CHECK(std::string(wordFor(w, 'v', 11800, 2)) == "Внимание");
  CHECK(std::string(wordFor(w, 'v', 12190, 2)) == "Внимание");
  CHECK(std::string(wordFor(w, 'v', 12200, 2)) == "Норма");
  CHECK(std::string(wordFor(w, 'v', 11795, 2)) == "Внимание");  // 11.795 goes as 11.80
  CHECK(std::string(wordFor(w, 'v', 11794, 2)) == "Разряжен");  // 11.79
  CHECK(std::string(wordFor(x.labels.words[CH_W1], 'w', 1000, 0)) == "Вода!");
  CHECK(std::string(wordFor(x.labels.words[CH_W1], 'w', 0, 0)) == "Сухо");
  CHECK(wordFor(x.labels.words[CH_INA1_I], 'i', 5000, 3) == nullptr);
}

TEST(chd_v1_example_11_2_rev_0d80_d111) {
  // Example 11.2: names cut to 20 bytes on a UTF-8 boundary (rule 9.2), rev 0d80, 239 bytes with the wrapper.
  Ex111 x;
  ChannelsSnapshot s = x.snap();
  const std::string want =
      "[{\"id\":\"ina1.v\",\"t\":\"v\",\"src\":17,\"lo\":11.8,\"hi\":15,\"n\":\"Аккумулято\"},"
      "{\"id\":\"ina1.i\",\"t\":\"i\",\"src\":33,\"sh\":10,\"pump\":1,\"on\":1,\"off\":0.6,\"n\":\"Трюмная по\"},"
      "{\"id\":\"w1\",\"t\":\"w\",\"src\":81,\"n\":\"Трюм\"}]";
  std::string arr = chdArray(s, 1);
  CHECK(arr == want);
  CHECK(chanRev(arr) == "0d80");
  CHECK_EQ(("{\"v\":1,\"r\":\"0d80\",\"c\":" + arr + "}").size(), 239u);
  // With names of 20 bytes or less the board's v1 text is the example's layout exactly.
  std::strcpy(s.e[0].name, "Аккумулятор");
  s.e[0].name[20] = 0;  // never reached: shows that the cut is the only difference
  setValues(s, {1, 1, 1}, {12840, 0, 0}, 1);
  CHECK(chvJson(s, "0d80", 1) == "{\"r\":\"0d80\",\"v\":[12.84,0.000,\"dry\"]}");  // no "o" in v1
  // v1: a channel without Priority has no lo / hi ("no field - no alarm"); v2 keeps the whole name.
  s.e[0].prio = false;
  std::strcpy(s.e[2].name, "Трюм носовой левый");  // 34 bytes
  arr = chdArray(s, 1);
  CHECK(arr.find("{\"id\":\"ina1.v\",\"t\":\"v\",\"src\":17,\"n\"") != std::string::npos);
  CHECK(arr.find("\"n\":\"Трюм носов\"") != std::string::npos);  // 19 bytes: the next letter would pass 20
  CHECK(chdArray(s, 2).find("\"n\":\"Трюм носовой левый\"") != std::string::npos);
}

TEST(chd_v2_example_11_3_rev_b4b1_d111) {
  ChannelsSnapshot s;
  s.n = 6;
  ChannelEntry* e = s.e;
  e[0].id = "ina1.v"; e[0].type = 'v'; e[0].src = 17; e[0].prio = true; e[0].hasLo = e[0].hasHi = true;
  e[0].lo = 21600; e[0].hi = 30000;
  e[1].id = "ina2.v"; e[1].type = 'v'; e[1].src = 22; e[1].show = false;
  e[1].hasLo = e[1].hasHi = true; e[1].lo = 21600; e[1].hi = 30000;  // kept, not sent without Priority
  e[2].id = "ina2.i"; e[2].type = 'i'; e[2].src = 37; e[2].decimals = 3; e[2].shuntUohm = 750; e[2].prio = true;
  e[2].onMa = 2500; e[2].offMa = 1500; std::strcpy(e[2].name, "Пресная вода");
  e[3].id = "clamp2.i"; e[3].type = 'i'; e[3].src = 34; e[3].onMa = 1000; e[3].offMa = 600;
  e[4].id = "t1"; e[4].type = 't'; e[4].src = 49; e[4].decimals = 1; e[4].prio = true; e[4].hasLo = e[4].hasHi = true;
  e[4].lo = -25000; e[4].hi = -12000; std::strcpy(e[4].name, "Морозилка");
  e[5].id = "sht1.h"; e[5].type = 'h'; e[5].src = 65; e[5].decimals = 1; e[5].prio = true; e[5].hasLo = e[5].hasHi = true;
  e[5].lo = 20000; e[5].hi = 75000;
  ChannelWords& w = e[5].words;
  w.n = 3; w.b[0] = 40000; w.b[1] = 65000;
  std::strcpy(w.t[0], "Сухо"); std::strcpy(w.t[1], "Норма"); std::strcpy(w.t[2], "Сыро");
  const std::string want =
      "[{\"id\":\"ina1.v\",\"t\":\"v\",\"src\":17,\"p\":1,\"lo\":21.6,\"hi\":30},"
      "{\"id\":\"ina2.v\",\"t\":\"v\",\"src\":22,\"d\":0},"
      "{\"id\":\"ina2.i\",\"t\":\"i\",\"src\":37,\"sh\":0.75,\"p\":1,\"on\":2.5,\"off\":1.5,\"n\":\"Пресная вода\"},"
      "{\"id\":\"clamp2.i\",\"t\":\"i\",\"src\":34},"
      "{\"id\":\"t1\",\"t\":\"t\",\"src\":49,\"p\":1,\"lo\":-25,\"hi\":-12,\"n\":\"Морозилка\"},"
      "{\"id\":\"sht1.h\",\"t\":\"h\",\"src\":65,\"p\":1,\"lo\":20,\"hi\":75,\"x\":[\"Сухо\",40,\"Норма\",65,\"Сыро\"]}]";
  std::string arr = chdArray(s, 2);
  CHECK(arr == want);
  CHECK(chanRev(arr) == "b4b1");
  e[0].valid = true; e[0].value = 24900;
  e[1].valid = true; e[1].value = 13200;
  e[2].valid = true; e[2].value = 0;
  e[4].valid = true; e[4].value = -18400;
  e[5].valid = true; e[5].value = 58000;
  CHECK(chvJson(s, "b4b1", 2) == "{\"r\":\"b4b1\",\"v\":[24.90,13.20,0.000,null,-18.4,58.0],\"o\":0}");
  e[4].out = e[5].out = true;
  CHECK(chvJson(s, "b4b1", 2).find(",\"o\":48}") != std::string::npos);  // bit 4 (t1) = 16, bit 5 (sht1.h) = 32
  e[1].out = true;  // no Priority: the bit stays 0
  CHECK(chvJson(s, "b4b1", 2).find(",\"o\":48}") != std::string::npos);
  CHECK(std::string(wordFor(w, 'h', 58000, 1)) == "Норма");
  CHECK(std::string(wordFor(w, 'h', 39900, 1)) == "Сухо");
  CHECK(std::string(wordFor(w, 'h', 65000, 1)) == "Сыро");
  CHECK(chanRev("[]") == "4412");
  CHECK(chanRev("123456789") == "29b1");
}

TEST(chd_v2_all_channels_at_the_limits_fit_the_8_kb_heartbeat_d111) {
  // Every channel of the board (25), everything at the limits: 32-byte names, 4 words of 24 bytes, all fields.
  ChannelsSnapshot s;
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.prio = kChanAll;
  cc.hide = kChanAll;
  cc.hasLo = cc.hasHi = kChanAll;
  ChannelLabels lab;
  for (uint8_t i = 0; i < kChanCount; ++i) {
    cc.cur[chanCur((ChanId)i) < kCurIds ? chanCur((ChanId)i) : 0] = {1234, 45678};
    std::strcpy(lab.name[i], "Абвгдежзийклмноп");  // 32 bytes
    ChannelWords& w = lab.words[i];
    w.n = chanType((ChanId)i) == 'w' ? 2 : 4;
    for (int k = 0; k < 3; ++k) w.b[k] = -10100 + k * 7700;
    for (int k = 0; k < 4; ++k) std::strcpy(w.t[k], "Абвгдежзийкл");  // 24 bytes
  }
  for (uint8_t i = 0; i < kChanCount; ++i) {
    describeChannel((ChanId)i, v5, cc, &lab, true, false, s.e[s.n]);
    s.e[s.n].valid = true;
    s.e[s.n].value = -12345;
    ++s.n;
  }
  std::string arr = chdArray(s, 2);
  std::string chv = chvJson(s, chanRev(arr), 2);
  std::printf("    chd v2, %u channels at the limits: %zu bytes, chv %zu bytes\n", s.n, arr.size(), chv.size());
  CHECK(arr.size() + chv.size() < 8192 - 700);  // the rest of the heartbeat (fw, time, ota, lh) is below 700 bytes
}

// ---------- names, strings, words ----------

TEST(channel_default_names_table_4_1_d111) {
  CHECK(std::string(defaultName(CH_INA1_V)) == "Voltage 1");
  CHECK(std::string(defaultName(CH_INA4_V)) == "Voltage 4");
  CHECK(std::string(defaultName(CH_INA3_I)) == "Current 3");
  CHECK(std::string(defaultName(CH_DIV1_V)) == "Divider voltage 1");  // by id, not by role (also when it is V1)
  CHECK(std::string(defaultName(CH_DIV4_V)) == "Divider voltage 4");
  CHECK(std::string(defaultName(CH_CLAMP2_I)) == "Clamp current 2");
  CHECK(std::string(defaultName((ChanId)(CH_T1 + 2))) == "Temperature 3");
  CHECK(std::string(defaultName(CH_SHT_T)) == "Enclosure temperature");
  CHECK(std::string(defaultName(CH_SHT_H)) == "Humidity");
  CHECK(std::string(defaultName(CH_W1)) == "Bilge water");
  for (uint8_t i = 0; i < kChanCount; ++i) CHECK(defaultName((ChanId)i)[0] != 0);
  // Ids, order and count: INA226 #1..#4, dividers, clamps, DS18B20, SHT, water (25 channels).
  CHECK_EQ((int)kChanCount, 25);
  CHECK(std::string(chanName(CH_INA3_V)) == "ina3.v");
  CHECK(std::string(chanName(CH_INA4_I)) == "ina4.i");
  CHECK(chanIna(CH_INA4_I) && !chanIna(CH_INA4_V) && !chanIna(CH_CLAMP1_I));
  CHECK_EQ(chanDecimals(CH_INA3_I), 3);
  CHECK_EQ(chanDecimals(CH_CLAMP2_I), 2);
  CHECK_EQ(chanDecimals(CH_SHT_H), 1);
  // The old 21 channels keep their 3.5.x order.
  CHECK_EQ(chanV1(0), CH_INA1_V);
  CHECK_EQ(chanV1(3), CH_INA2_I);
  CHECK_EQ(chanV1(4), CH_DIV1_V);
  CHECK_EQ(chanV1(20), CH_W1);
  CHECK_EQ(chanV1(21), kChanCount);
}

TEST(channel_sources_both_ways_with_four_ina226_d111) {
  SensorConfig v5;
  // INA226 #3 / #4 (D108 table): bus voltage 0x17 / 0x18, shunt 0x26 / 0x27.
  CHECK_EQ(chanSrc(CH_INA3_V, v5, true), 0x17u);
  CHECK_EQ(chanSrc(CH_INA4_V, v5, true), 0x18u);
  CHECK_EQ(chanSrc(CH_INA3_I, v5, true), 0x26u);
  CHECK_EQ(chanSrc(CH_INA4_I, v5, true), 0x27u);
  // INA226 #4 as the main pump: slot 0 (0x21), INA226 #1 then in its own slot.
  v5.mainInaN = 4;
  CHECK_EQ(mainCur(v5), CUR_INA4);
  CHECK_EQ(chanSrc(CH_INA4_I, v5, true), 0x21u);
  CHECK_EQ(chanSrc(CH_INA1_I, v5, true), 0x24u);
  for (uint8_t m : {0, 2, 3, 4})
    for (uint8_t src : {kCurSrcHsts, kCurSrcIna})
      for (bool v1 : {false, true}) {
        v5.mainInaN = m;
        v5.current1Src = src;
        for (uint8_t i = 0; i < kChanCount; ++i) {
          ChanId id = (ChanId)i;
          if (id == CH_INA1_V && !v1) continue;  // not read outside V1 (slot 4 has no channel then)
          CHECK_EQ(chanOfSrc(chanSrc(id, v5, v1), v5, v1), id);
        }
        for (uint8_t s = 0; s < kCurrentSlots; ++s) {
          CurId k = curOfSlot(s, v5);
          if (k != kCurIds) CHECK_EQ(slotOfCur(k, v5), s);
        }
      }
}

TEST(channel_strings_utf8_and_words_rules_d111) {
  CHECK(utf8Ok("Трюм", 1, 32));
  CHECK(utf8Ok("", 0, 32));
  CHECK(!utf8Ok("", 1, 32));
  CHECK(!utf8Ok("a\tb", 0, 32));         // control character
  CHECK(!utf8Ok("a\xD0", 0, 32));        // broken sequence
  CHECK(!utf8Ok("\xC0\xAF", 0, 32));     // overlong
  CHECK(!utf8Ok("\xED\xA0\x80", 0, 32)); // surrogate
  CHECK(!utf8Ok("\xC2\x85", 0, 32));     // C1 control
  CHECK(utf8Ok("Абвгдежзийклмноп", 1, 32));    // 32 bytes
  CHECK(!utf8Ok("Абвгдежзийклмнопр", 1, 32));  // 34 bytes
  CHECK(utf8Ok("<b>x</b> \"q\"", 1, 32));      // stored as is; escaped where shown
  char out[33];
  utf8Cut(out, "Абвгдежзийк", 21);  // 22 bytes -> 20: never half a letter
  CHECK(std::string(out) == "Абвгдежзий");
  utf8Cut(out, "abc", 20);
  CHECK(std::string(out) == "abc");
  ChannelWords w;
  CHECK(wordsProblem(w, 'v', 2) == nullptr);  // none
  w.n = 1;
  CHECK(wordsProblem(w, 'v', 2) != nullptr);
  w.n = 3;
  w.b[0] = 11800;
  w.b[1] = 12200;
  std::strcpy(w.t[0], "Разряжен");
  std::strcpy(w.t[1], "Внимание");
  std::strcpy(w.t[2], "Норма");
  CHECK(wordsProblem(w, 'v', 2) == nullptr);
  w.b[1] = 11800;
  CHECK(wordsProblem(w, 'v', 2) != nullptr);  // bounds must rise
  w.b[1] = 12205;
  CHECK(wordsProblem(w, 'v', 2) != nullptr);  // 3 decimals on a 2-decimal channel
  w.b[1] = 12200;
  std::strcpy(w.t[2], "");
  CHECK(wordsProblem(w, 'v', 2) != nullptr);  // empty text
  std::strcpy(w.t[2], "Абвгдежзийкл");          // 24 bytes
  CHECK(wordsProblem(w, 'v', 2) == nullptr);
  ChannelWords water;
  water.n = 2;
  std::strcpy(water.t[0], "Сухо");
  std::strcpy(water.t[1], "Вода!");
  CHECK(wordsProblem(water, 'w', 0) == nullptr);
  water.n = 3;
  CHECK(wordsProblem(water, 'w', 0) != nullptr);
  CHECK_EQ(roundedMilli(12345, 2), 12350);
  CHECK_EQ(roundedMilli(-12345, 2), -12350);  // half away from zero
  CHECK_EQ(roundedMilli(-18449, 1), -18400);
}

TEST(edge_set_follows_the_log_d111) {
  EdgeSet s;
  CHECK(!s.any());
  s.apply(EV_ALARM_RAISED, LF_THRESHOLD | LF_REFERENCE, 0x11);
  s.apply(EV_ALARM_RAISED, LF_THRESHOLD, 0x51);
  CHECK(s.out(0x11) && s.out(0x51) && !s.out(0x21));
  s.apply(EV_ALARM_RAISED, LF_SIM, 0x21);  // simulation: ignored
  CHECK(!s.out(0x21));
  s.apply(EV_VALUE, 0, 0x11);
  CHECK(s.out(0x11));
  s.apply(EV_ALARM_CLEARED, LF_ENDED, 0x11);
  CHECK(!s.out(0x11) && s.any());
  s.clear();
  CHECK(!s.any());
}

// ---------- edges (section 7) ----------

TEST(edges_hold_hysteresis_and_one_state_for_low_and_high_d111) {
  Log2 l;
  SensorEngine e(Log2::sink, &l);  // default: Priority on V1, norm 10.8 .. 15 V
  e.reset(false, true);
  volt(e, 12600, 0, 20000);
  CHECK_EQ(l.edges(), 0u);  // start in norm: nothing
  volt(e, 10000, 20000, 29000);
  CHECK_EQ(l.edges(), 0u);  // 9 s
  volt(e, 10000, 29000, 31000);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 1u);
  const LogEventInput* r = l.last(EV_ALARM_RAISED);
  CHECK_EQ(r->flags, LF_THRESHOLD);  // ordinary edge: no REFERENCE, no HIGH
  CHECK_EQ(r->severity, SEV_ALARM);
  CHECK_EQ(r->source, SRC_VOLT);
  CHECK_EQ(r->data[4], MET_VOLTAGE);
  volt(e, 16000, 31000, 90000);  // below -> above without norm: the same state
  CHECK_EQ(l.edges(), 1u);
  volt(e, 14900, 90000, 130000);  // within one step of hi
  CHECK_EQ(l.edges(), 1u);
  volt(e, 14700, 130000, 139000);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 0u);
  volt(e, 14700, 139000, 141000);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 1u);
  CHECK_EQ(l.last(EV_ALARM_CLEARED)->flags, 0);
  CHECK_EQ(l.last(EV_ALARM_CLEARED)->severity, SEV_INFO);
  volt(e, 15500, 141000, 160000);
  CHECK((l.last(EV_ALARM_RAISED)->flags & (LF_HIGH | LF_REFERENCE)) == LF_HIGH);
  // A short dip back interrupts the hold.
  volt(e, 12000, 160000, 165000);
  volt(e, 15500, 165000, 170000);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 1u);
}

TEST(edges_reference_on_start_priority_norm_change_and_return_d111) {
  // G1: the first reading out of norm gives RAISED + REFERENCE 10 s later (first reading at 15 s -> 25 s).
  Log2 l;
  SensorEngine e(Log2::sink, &l);
  e.reset(false, true);
  volt(e, 10000, 15000, 26000, &l);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 1u);
  CHECK(l.last(EV_ALARM_RAISED)->flags & LF_REFERENCE);
  CHECK(l.r.back().ms <= 25000);
  // Norm changed while out: CLEARED + ENDED (value 0), then evaluated anew: RAISED + REFERENCE.
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  v5.volt[0].lowMv = 11500;
  g_now = 26000;
  e.configure(v5, cc);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 1u);
  const LogEventInput* c = l.last(EV_ALARM_CLEARED);
  CHECK(c->flags & LF_ENDED);
  CHECK_EQ(c->valueI32(), 0);
  volt(e, 11000, 26000, 37000, &l);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 2u);
  CHECK(l.last(EV_ALARM_RAISED)->flags & LF_REFERENCE);
  // An unrelated setting (calibration) changes nothing.
  v5.volt[0].gainPpm = 1010000;
  e.configure(v5, cc);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 1u);
  // Priority removed: ENDED; while off no edges at all.
  cc.prio &= ~chBit(CH_DIV1_V);
  e.configure(v5, cc);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 2u);
  CHECK(l.last(EV_ALARM_CLEARED)->flags & LF_ENDED);
  volt(e, 9000, 37000, 100000, &l);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 2u);
  CHECK(!e.alarmActive(SRC_VOLT));
  // Priority on while out: REFERENCE.
  cc.prio |= chBit(CH_DIV1_V);
  e.configure(v5, cc);
  volt(e, 9000, 100000, 111000, &l);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 3u);
  CHECK(l.last(EV_ALARM_RAISED)->flags & LF_REFERENCE);
  // Started in norm, later out: an ordinary edge.
  Log2 m;
  SensorEngine f(Log2::sink, &m);
  f.reset(false, true);
  volt(f, 12600, 0, 3000);
  volt(f, 10000, 3000, 14000);
  CHECK_EQ(m.count(EV_ALARM_RAISED), 1u);
  CHECK(!(m.last(EV_ALARM_RAISED)->flags & LF_REFERENCE));
}

TEST(edges_value_missing_30_s_ends_and_return_starts_anew_d111) {
  Log2 l;
  SensorEngine e(Log2::sink, &l);
  e.reset(false, true);
  volt(e, 16000, 0, 12000, &l);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 1u);
  idle(e, l, 12000, 41000);  // 30 s without a value: still evaluated
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 0u);
  idle(e, l, 41000, 43000);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 1u);
  CHECK(l.last(EV_ALARM_CLEARED)->flags & LF_ENDED);
  CHECK(!e.alarmActive(SRC_VOLT));
  volt(e, 16000, 43000, 54000, &l);  // the sensor is back, out of norm: a new episode
  CHECK_EQ(l.count(EV_ALARM_RAISED), 2u);
  CHECK(l.last(EV_ALARM_RAISED)->flags & LF_REFERENCE);
  // A gap shorter than 30 s does not interrupt anything.
  idle(e, l, 54000, 80000);
  volt(e, 16000, 80000, 85000, &l);
  CHECK_EQ(l.edges(), 3u);
}

TEST(edges_current_norm_optional_pump_runs_by_priority_d111) {
  auto feed = [](SensorEngine& e, int32_t ma, uint64_t from, uint64_t to) {
    for (uint64_t t = from; t < to; t += 100) {
      g_now = t;
      e.current(0, (int32_t)((kZeroNominalUv + (int64_t)ma * 25 / 2) / 2), t);
    }
  };
  Log2 l;
  SensorEngine e(Log2::sink, &l);
  e.reset(false, true);
  // Default: clamp 1 is pump 1 with Priority and no norm: pump runs, no edges.
  feed(e, 0, 0, 31000);
  feed(e, 9000, 31000, 60000);
  CHECK(e.pump(0).running);
  CHECK_EQ(l.edges(), 0u);
  // With an upper bound of 8 A: an edge after 10 s above it.
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.hasHi |= chBit(CH_CLAMP1_I);
  cc.cur[CUR_CLAMP1].hiMa = 8000;
  CHECK(cc.validate(v5) == nullptr);
  e.configure(v5, cc);
  feed(e, 9000, 60000, 71000);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 1u);
  CHECK(l.last(EV_ALARM_RAISED)->flags & LF_HIGH);
  CHECK(l.last(EV_ALARM_RAISED)->flags & LF_REFERENCE);  // the norm was just set
  CHECK_EQ(l.last(EV_ALARM_RAISED)->data[4], MET_CURRENT);
  CHECK(e.pump(0).running);  // the configuration change keeps the run
  // Without Priority: neither pump runs nor edges.
  cc.prio &= ~chBit(CH_CLAMP1_I);
  e.configure(v5, cc);
  CHECK(!e.pump(0).running);
  CHECK(l.last(EV_ALARM_CLEARED) && (l.last(EV_ALARM_CLEARED)->flags & LF_ENDED));
  size_t n = l.r.size();
  feed(e, 0, 71000, 80000);
  feed(e, 9000, 80000, 100000);
  CHECK_EQ(l.r.size(), n + 0);  // only debug values would be written (debug profile records are EV_DEBUG_VALUE)
  for (size_t i = n; i < l.r.size(); ++i) CHECK(l.r[i].ev.type == EV_DEBUG_VALUE);
}

TEST(edges_norm_validation_d111) {
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  CHECK(cc.validate(v5) == nullptr);
  cc.hasLo &= ~chBit(CH_DIV1_V);
  CHECK(cc.validate(v5) == nullptr);  // one bound is enough
  cc.hasHi &= ~chBit(CH_DIV1_V);
  CHECK(cc.validate(v5) != nullptr);  // v with Priority needs a norm
  cc.prio &= ~chBit(CH_DIV1_V);
  CHECK(cc.validate(v5) == nullptr);  // without Priority it may have none
  cc.prio |= chBit(CH_INA2_I);         // current: Priority without a norm is fine (pump runs only)
  CHECK(cc.validate(v5) == nullptr);
  cc.hasLo |= chBit(CH_INA2_I);
  cc.hasHi |= chBit(CH_INA2_I);
  cc.cur[CUR_INA2] = {5000, 4000};
  CHECK(cc.validate(v5) != nullptr);
  cc.cur[CUR_INA2] = {1000, 120000};
  CHECK(cc.validate(v5) != nullptr);
  cc.cur[CUR_INA2] = {1000, 8000};
  CHECK(cc.validate(v5) == nullptr);
}

TEST(edges_water_with_priority_d111) {
  // Electrode resistance: 500 ohm wet, open electrodes dry; a cycle every second.
  auto feedW = [](SensorEngine& e, bool wet, uint64_t from, uint64_t to) {
    for (uint64_t t = from; t < to; t += 1000) {
      g_now = t;
      WaterSample s;
      simWaterPhases(wet ? 500 : kWaterOpen, s.v1Uv, s.v2Uv);
      e.water(s, t);
    }
  };
  Log2 l;
  SensorEngine e(Log2::sink, &l);
  e.reset(false, true);
  feedW(e, false, 0, 20000);
  CHECK_EQ(l.edges(), 0u);
  feedW(e, true, 20000, 60000);
  CHECK_EQ(l.count(EV_WATER_ON), 1u);  // as before
  CHECK_EQ(l.count(EV_ALARM_RAISED), 1u);
  const LogEventInput* r = l.last(EV_ALARM_RAISED);
  CHECK_EQ(r->source, SRC_WATER);
  CHECK_EQ(r->valueI32(), 1000);
  CHECK_EQ(r->flags & (LF_HIGH | LF_REFERENCE), 0);
  feedW(e, false, 60000, 120000);
  CHECK_EQ(l.count(EV_WATER_OFF), 1u);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 1u);
  // Without Priority: WATER_ON / OFF only.
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.prio &= ~chBit(CH_W1);
  e.configure(v5, cc);
  feedW(e, true, 120000, 200000);
  CHECK_EQ(l.count(EV_WATER_ON), 2u);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 1u);
}

TEST(edges_simulation_main_pump_v1_reader_and_log_clear_d111) {
  Log2 l;
  SensorEngine e(Log2::sink, &l);
  e.reset(false, true);
  volt(e, 16000, 0, 12000);
  CHECK(e.alarmActive(SRC_VOLT));
  // Simulation on: the real episode ends with a real record (no SIM flag); its own records carry SIM.
  g_now = 12000;
  e.reset(true, false);
  const LogEventInput* c = l.last(EV_ALARM_CLEARED);
  CHECK(c && (c->flags & LF_ENDED) && !(c->flags & LF_SIM));
  volt(e, 16000, 12000, 24000);
  CHECK(l.last(EV_ALARM_RAISED)->flags & LF_SIM);
  e.reset(false, false);  // simulation off: its open episode ends inside the simulation
  CHECK(l.last(EV_ALARM_CLEARED)->flags & LF_SIM);
  // V1 reader changes (INA226 #1 found / lost): slot 0 is another channel now, evaluated anew.
  volt(e, 16000, 24000, 36000);
  size_t cleared = l.count(EV_ALARM_CLEARED);
  e.setV1Ina(true);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), cleared + 1);
  volt(e, 16000, 36000, 47000);
  CHECK(l.last(EV_ALARM_RAISED)->flags & LF_REFERENCE);
  // Log cleared: evaluated anew without a record; the next edge has REFERENCE again.
  size_t n = l.r.size();
  e.forgetRecorded();
  CHECK_EQ(l.r.size(), n);
  volt(e, 16000, 47000, 58000);
  CHECK(l.last(EV_ALARM_RAISED)->flags & LF_REFERENCE);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 5u);  // start, simulation, after it, new V1 reader, after the log clear
  // Main pump moves from clamp 1 to INA226 #1 (slot 0 changes channel): CLEARED + ENDED on 0x21.
  Log2 p;
  SensorEngine f(Log2::sink, &p);
  f.reset(false, true);
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.hasHi |= chBit(CH_CLAMP1_I);
  cc.cur[CUR_CLAMP1].hiMa = 5000;
  f.configure(v5, cc);
  for (uint64_t t = 0; t < 12000; t += 100) {
    g_now = t;
    f.current(0, (int32_t)((kZeroNominalUv + (int64_t)9000 * 25 / 2) / 2), t);
  }
  CHECK(f.alarmActive(SRC_CURRENT));
  cc.main = CUR_INA1;
  cc.mirrorToV5(v5);
  f.configure(v5, cc);
  CHECK(p.last(EV_ALARM_CLEARED) && p.last(EV_ALARM_CLEARED)->source == SRC_CURRENT &&
        (p.last(EV_ALARM_CLEARED)->flags & LF_ENDED));
  CHECK(!f.alarmActive(SRC_CURRENT));
}

// ---------- life sign (G2, section 7.2 / 12.2) ----------

TEST(life_sign_one_record_a_minute_for_a_day_long_episode_d111) {
  Log2 l;
  SensorEngine e(Log2::sink, &l);
  e.reset(false, true);
  volt(e, 10000, 0, 11000, &l);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 1u);
  size_t from = l.r.size();
  uint64_t t0 = l.r.back().ms;
  volt(e, 10000, 11000, t0 + 86400000 + 1000, &l);  // a day, the same value: no other record at all
  size_t alive = 0;
  uint64_t prev = t0, maxGap = 0;
  for (size_t i = from; i < l.r.size(); ++i) {
    const Rec& x = l.r[i];
    CHECK(x.ev.type == EV_VALUE && x.ev.flags == 0 && x.ev.source == SRC_VOLT);
    if (x.ms > t0 + 86400000) break;
    ++alive;
    maxGap = x.ms - prev > maxGap ? x.ms - prev : maxGap;
    prev = x.ms;
  }
  CHECK_EQ(alive, 1440u);
  CHECK(maxGap <= 60000);
  CHECK(l.r.back().ev.valueI32() >= 9990 && l.r.back().ev.valueI32() <= 10010);
  // Back in norm: no more life signs.
  volt(e, 12600, t0 + 86401000, t0 + 86420000, &l);
  CHECK_EQ(l.count(EV_ALARM_CLEARED), 1u);
  volt(e, 12600, t0 + 86420000, t0 + 86420000 + 600000, &l);  // at most the D100 record of the change
  size_t n = l.r.size();
  volt(e, 12600, t0 + 86420000 + 600000, t0 + 86420000 + 1200000, &l);
  CHECK_EQ(l.r.size(), n);
}

TEST(life_sign_not_written_when_the_log_gets_records_anyway_d111) {
  Log2 l;
  SensorEngine e(Log2::sink, &l);
  e.reset(false, true);
  volt(e, 10000, 0, 11000, &l);
  CHECK_EQ(l.count(EV_ALARM_RAISED), 1u);
  size_t n = l.r.size();
  uint64_t other = 0;  // another task writes every 30 s
  for (uint64_t t = 11000; t < 3600000; t += 1000) {
    g_now = t;
    e.voltage(0, uvMv(10000), t);
    if (t % 30000 == 0) other = t;
    e.tick(t, other > l.lastMs() ? other : l.lastMs());
  }
  CHECK_EQ(l.r.size(), n);
}

TEST(life_sign_names_the_first_channel_out_of_norm_in_description_order_d111) {
  Log2 l;
  SensorEngine e(Log2::sink, &l);
  e.reset(false, true);
  for (uint64_t t = 0; t < 12000; t += 1000) {
    g_now = t;
    e.temperature(2, 70000, t);    // T3 above 60 C
    e.voltage(1, uvMv(16000), t);  // V2 (div2.v) above 15 V: earlier in the description than T3
  }
  CHECK_EQ(l.count(EV_ALARM_RAISED), 1u);  // T3; V2 is switched off by default
  SensorConfig v5;
  v5.voltEnabled = 0x03;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  e.configure(v5, cc);
  for (uint64_t t = 12000; t < 24000; t += 1000) {
    g_now = t;
    e.temperature(2, 70000, t);
    e.voltage(1, uvMv(16000), t);
  }
  CHECK_EQ(l.count(EV_ALARM_RAISED), 2u);
  for (uint64_t t = 24000; t < 24000 + 61000; t += 1000) {
    g_now = t;
    e.temperature(2, 70000, t);
    e.voltage(1, uvMv(16000), t);
    e.tick(t, l.lastMs());
  }
  CHECK(l.r.back().ev.type == EV_VALUE && l.r.back().ev.source == SRC_VOLT + 1);
  CHECK_EQ(l.r.back().ev.flags, 0);
}
