// D111 section 13: blocks ym-sens/ch3, nm2, words; first start of 3.6.0 after 3.5.x; rollback to 3.5.16 and the
// way back. The 3.5.16 side is the real code of firmware 3.5.16 (tests/host/legacy_3516), in namespace ysens35.
#include <cstring>
#include <string>

#include "core/channels.h"
#include "core/sensor_config.h"
#include "test.h"

#define ysens ysens35
#include "legacy_3516/sensor_config.cpp"
#undef ysens

using namespace ysens;
namespace o35 = ysens35;

namespace {

// What the page's Save does before writing (sensors.cpp storeConfig).
void prepare(SensorConfig& c5, ChannelConfig& cc) {
  cc.pumpsFromPrio();
  cc.fixMain();
  cc.mirrorToV5(c5);
  cc.v5OnMa = c5.pumpOnMa;
  cc.v5OffMa = c5.pumpOffMa;
  cc.v5OnMs = c5.pumpOnMs;
  cc.v5OffMs = c5.pumpOffMs;
  cc.v5Src = c5.current1Src;
}

struct Blocks {  // NVS as written by one firmware
  uint8_t v5[SensorConfig::kPackedSize];
  uint8_t ch[ChannelConfig::kPackedSize];
  uint8_t ch2[ChannelConfig::kPacked2Size];
  uint8_t ch3[ChannelConfig::kPacked3Size];
  bool has3 = false;
};

Blocks write36(SensorConfig c5, ChannelConfig cc) {
  prepare(c5, cc);
  CHECK(c5.validate() == nullptr);
  CHECK(cc.validate(c5) == nullptr);
  Blocks b;
  c5.pack(b.v5);
  cc.pack(b.ch);
  cc.pack2(b.ch2);
  cc.pack3(b.ch3);
  b.has3 = true;
  return b;
}

// 3.5.16 at start reads v5, ch, ch2 (its sensors.cpp begin); false if it refuses a block.
bool read35(const Blocks& b, o35::SensorConfig& c5, o35::ChannelConfig& cc) {
  if (!c5.unpack(b.v5, sizeof(b.v5))) return false;
  if (!cc.unpack(b.ch, sizeof(b.ch))) return false;
  if (!cc.unpack2(b.ch2, sizeof(b.ch2))) return false;
  return cc.validate(c5) == nullptr;
}

// 3.5.16 saves (its storeConfig): mirror the main pump into v5, write v5, ch, ch2; ch3 stays as 3.6.0 left it.
void write35(Blocks& b, o35::SensorConfig c5, o35::ChannelConfig cc) {
  cc.fixMain();
  cc.mirrorToV5(c5);
  cc.v5OnMa = c5.pumpOnMa;
  cc.v5OffMa = c5.pumpOffMa;
  cc.v5OnMs = c5.pumpOnMs;
  cc.v5OffMs = c5.pumpOffMs;
  cc.v5Src = c5.current1Src;
  CHECK(cc.validate(c5) == nullptr);
  c5.pack(b.v5);
  cc.pack(b.ch);
  cc.pack2(b.ch2);
}

ChannelLoad load36(const Blocks& b, SensorConfig& c5, ChannelConfig& cc, uint8_t roms = 0) {
  CHECK(c5.unpack(b.v5, sizeof(b.v5)));
  return loadChannels(c5, b.ch, sizeof(b.ch), b.ch2, sizeof(b.ch2), b.has3 ? b.ch3 : nullptr, sizeof(b.ch3), roms, cc);
}

// A 3.6.0 board as the owner set it: Priority on ina2.i (a second pump), off on div2.v and t1; hidden ina1.v;
// current norm on ina1.i; no lower bound on t2; INA226 #3 current is the main pump; sht1.t with Priority.
void ownerSetup(SensorConfig& c5, ChannelConfig& cc) {
  c5 = SensorConfig();
  c5.voltEnabled = 0x03;
  cc = ChannelConfig::fromV5(c5);
  cc.init2FromV5(c5);
  cc.initPrio(c5, 0x03);
  cc.prio |= chBit(CH_INA2_I) | chBit(CH_SHT_T) | chBit(CH_INA3_I);
  cc.prio &= ~(chBit(CH_DIV2_V) | chBit(CH_T1) | chBit(CH_CLAMP1_I) | chBit(CH_INA1_I) | chBit(CH_CLAMP2_I));
  cc.setInaCurrentOn(2, true);
  cc.setInaCurrentOn(3, true);
  cc.hide = chBit(CH_INA1_V);
  cc.cur[CUR_INA1] = {0, 8000};
  cc.cur[CUR_INA3] = {500, 20000};
  cc.hasLo &= ~chBit((ChanId)(CH_T1 + 1));
  InaCal k;
  k.shuntUohm = 500;
  k.gainPpm = 1010000;
  k.zeroNv = -1200;
  k.invert = 1;
  cc.setInaCal(3, c5, k);
  cc.pump[CUR_INA3].onMa = 2500;
  cc.pump[CUR_INA3].offMs = 4000;
  cc.main = CUR_INA3;
}

}  // namespace

TEST(nvs_ch3_roundtrip_keeps_priority_show_norms_ina3_and_main_d111) {
  SensorConfig c5;
  ChannelConfig cc;
  ownerSetup(c5, cc);
  Blocks b = write36(c5, cc);
  SensorConfig r5;
  ChannelConfig r;
  ChannelLoad ld = load36(b, r5, r);
  CHECK(!ld.dirty);  // nothing to migrate: no write at start
  CHECK_EQ(r.prio, cc.prio);
  CHECK_EQ(r.hide, chBit(CH_INA1_V));
  CHECK_EQ(r.hasLo, cc.hasLo);
  CHECK_EQ(r.hasHi, cc.hasHi);
  CHECK_EQ(r.cur[CUR_INA1].hiMa, 8000);
  CHECK_EQ(r.cur[CUR_INA3].loMa, 500);
  CHECK_EQ(r.cur[CUR_INA3].hiMa, 20000);
  CHECK_EQ(r.main, (uint8_t)CUR_INA3);
  r.mirrorToV5(r5);  // as sensors.cpp begin does after loading
  CHECK_EQ(mainCur(r5), CUR_INA3);
  InaCal k = r.inaCal(3, r5);
  CHECK(k.shuntUohm == 500 && k.gainPpm == 1010000 && k.zeroNv == -1200 && k.invert == 1);
  CHECK(r.inaCurrentOn(3, r5) && r.inaCurrentOn(2, r5));
  CHECK(r.pump[CUR_INA3].onMa == 2500 && r.pump[CUR_INA3].offMs == 4000 && r.pump[CUR_INA3].pump == 1);
  CHECK(r.pump[CUR_INA2].pump == 1 && r.pump[CUR_CLAMP1].pump == 0 && r.shtAlarm == ChannelConfig::kShtTemp);
  // Bad blocks are refused and leave the fields alone.
  ChannelConfig x;
  uint8_t bad[ChannelConfig::kPacked3Size];
  memcpy(bad, b.ch3, sizeof(bad));
  bad[0] = 9;
  CHECK(!x.unpack3(bad, sizeof(bad)));
  CHECK(!x.unpack3(b.ch3, sizeof(b.ch3) - 1));
  CHECK_EQ(x.prio, ChannelConfig::kPrioDefault);
}

TEST(nvs_first_start_after_3516_priority_from_pumps_and_alarms_d111) {
  // 3.5.16 board: pumps clamp 1, clamp 2, INA226 #1 (3.5.11 defaults) and INA226 #2 marked; V2 on; SHT humidity
  // alarm on; water fitted; T1 and T3 pinned to ROMs.
  o35::SensorConfig c5;
  c5.voltEnabled = 0x03;
  o35::ChannelConfig cc = o35::ChannelConfig::fromV5(c5);
  cc.init2FromV5(c5);
  cc.extra |= o35::ChannelConfig::kIna2I;
  cc.pump[o35::CUR_INA2].pump = 1;
  cc.shtAlarm = o35::ChannelConfig::kShtRh;
  cc.tempOwn = 1;
  cc.tLowC10[0] = 20;
  Blocks b;
  b.has3 = false;
  write35(b, c5, cc);
  SensorConfig r5;
  ChannelConfig r;
  ChannelLoad ld = load36(b, r5, r, 0x05);
  CHECK(ld.dirty);
  CHECK(ld.notes[0] && std::string(ld.notes[0]).find("first start of the 3.6.0 settings") != std::string::npos);
  // Section 13.2.
  for (uint8_t k = 0; k < kCurIdsV1; ++k) CHECK_EQ(r.prioOn(chanOfCur(k)), cc.pump[k].pump == 1);
  CHECK(r.prioOn(CH_INA1_I) && r.prioOn(CH_INA2_I) && r.prioOn(CH_CLAMP1_I) && r.prioOn(CH_CLAMP2_I));
  CHECK(r.prioOn(CH_INA1_V) && r.prioOn(CH_INA2_V) && r.prioOn(CH_DIV1_V) && r.prioOn(CH_DIV2_V));
  CHECK(!r.prioOn(CH_DIV3_V) && !r.prioOn(CH_DIV4_V));
  CHECK(r.prioOn(CH_T1) && !r.prioOn((ChanId)(CH_T1 + 1)) && r.prioOn((ChanId)(CH_T1 + 2)) && !r.prioOn((ChanId)(CH_T1 + 3)));
  CHECK(!r.prioOn(CH_SHT_T) && r.prioOn(CH_SHT_H) && r.prioOn(CH_W1));
  CHECK_EQ(r.hide, 0u);
  CHECK_EQ(r.hasLo, kChanNumeric);
  for (const CurNorm& n : r.cur) CHECK(n.loMa == 0 && n.hiMa == 0);
  // Norms: the existing limits.
  CHECK_EQ(r.tempLow(0, r5), 20);
  CHECK_EQ(r.volt[0].lowMv, cc.volt[0].lowMv);
  // Written back, then read again: the same and nothing more to do.
  Blocks b2 = write36(r5, r);
  SensorConfig q5;
  ChannelConfig q;
  CHECK(!load36(b2, q5, q, 0x05).dirty);
  CHECK_EQ(q.prio, r.prio);
}

TEST(nvs_rollback_to_3516_reads_what_3_6_0_wrote_d111) {
  SensorConfig c5;
  ChannelConfig cc;
  ownerSetup(c5, cc);
  Blocks b = write36(c5, cc);
  o35::SensorConfig o5;
  o35::ChannelConfig o;
  CHECK(read35(b, o5, o));  // 3.5.16 accepts v5, ch, ch2 (no "settings unreadable")
  // Section 13.4: pump flags = Priority of the current channels; sht alarms = Priority of sht1.*; the main pump
  // INA226 #3 is unknown there: clamp 1 (slot 0); names cut (tested below).
  CHECK(o.pump[o35::CUR_INA2].pump == 1 && o.pump[o35::CUR_INA1].pump == 0 && o.pump[o35::CUR_CLAMP1].pump == 0);
  CHECK(o.pump[o35::CUR_CLAMP2].pump == 0);
  CHECK_EQ(o.shtAlarm, o35::ChannelConfig::kShtTemp);
  CHECK_EQ(o.main, (uint8_t)o35::CUR_CLAMP1);
  CHECK_EQ(o35::mainCur(o5), o35::CUR_CLAMP1);
  CHECK(o.extra & o35::ChannelConfig::kIna2I);
  // The old name block keeps its 3.5.x layout.
  CHECK_EQ(ChannelNames::kPackedSize, (size_t)(1 + 21 * 21));
}

TEST(nvs_back_from_3516_takes_pump_marks_and_sht_alarms_changed_there_d111) {
  SensorConfig c5;
  ChannelConfig cc;
  ownerSetup(c5, cc);
  Blocks b = write36(c5, cc);
  // 3.5.16 runs and saves: clamp 1 marked as a pump, SHT alarm moved from temperature to humidity.
  o35::SensorConfig o5;
  o35::ChannelConfig o;
  CHECK(read35(b, o5, o));
  o.pump[o35::CUR_CLAMP1].pump = 1;
  o.shtAlarm = o35::ChannelConfig::kShtRh;
  write35(b, o5, o);
  SensorConfig r5;
  ChannelConfig r;
  ChannelLoad ld = load36(b, r5, r);
  CHECK(ld.dirty);
  CHECK(ld.notes[0] && std::string(ld.notes[0]).find("changed by older firmware") != std::string::npos);
  CHECK(r.prioOn(CH_CLAMP1_I) && r.prioOn(CH_INA2_I) && !r.prioOn(CH_INA1_I) && !r.prioOn(CH_CLAMP2_I));
  CHECK(!r.prioOn(CH_SHT_T) && r.prioOn(CH_SHT_H));
  // What 3.5.x cannot hold stays: Priority of voltages / T (off on div2.v and t1), show, norms, INA226 #3.
  CHECK(!r.prioOn(CH_DIV2_V) && !r.prioOn(CH_T1) && r.prioOn(CH_INA3_I));
  CHECK_EQ(r.hide, chBit(CH_INA1_V));
  CHECK_EQ(r.cur[CUR_INA1].hiMa, 8000);
  CHECK(!(r.hasLo & chBit((ChanId)(CH_T1 + 1))));
  CHECK_EQ(r.inaCal(3, r5).shuntUohm, 500u);
  // ch2.main untouched by 3.5.16 (clamp 1, as 3.6.0 wrote it for INA226 #3): the main pump is INA226 #3 again.
  CHECK_EQ(r.main, (uint8_t)CUR_INA3);
  // Unchanged 3.5.16 run: nothing taken, nothing to write.
  Blocks b2 = write36(r5, r);
  CHECK(read35(b2, o5, o));
  write35(b2, o5, o);
  ChannelConfig q;
  SensorConfig q5;
  CHECK(!load36(b2, q5, q).dirty);
  CHECK_EQ(q.prio, r.prio);
  CHECK_EQ(q.main, (uint8_t)CUR_INA3);
}

TEST(nvs_back_from_3516_main_pump_chosen_there_wins_d111) {
  SensorConfig c5;
  ChannelConfig cc;
  ownerSetup(c5, cc);
  Blocks b = write36(c5, cc);
  o35::SensorConfig o5;
  o35::ChannelConfig o;
  CHECK(read35(b, o5, o));
  o.pump[o35::CUR_INA1].pump = 1;  // owner picks INA226 #1 as the main pump in 3.5.16
  o.main = o35::CUR_INA1;
  write35(b, o5, o);
  SensorConfig r5;
  ChannelConfig r;
  load36(b, r5, r);
  CHECK(r.prioOn(CH_INA1_I));
  CHECK_EQ(r.main, (uint8_t)CUR_INA1);
  r.mirrorToV5(r5);
  CHECK_EQ(mainCur(r5), CUR_INA1);
}

TEST(nvs_names_and_words_blocks_and_names_changed_in_3516_d111) {
  ChannelLabels l;
  std::strcpy(l.name[CH_INA1_I], "Трюмная помпа");  // 25 bytes
  std::strcpy(l.name[CH_DIV2_V], "House");
  std::strcpy(l.name[CH_INA3_V], "Генератор");
  ChannelWords& w = l.words[CH_INA1_V];
  w.n = 3;
  w.b[0] = 11800;
  w.b[1] = 12200;
  std::strcpy(w.t[0], "Разряжен");
  std::strcpy(w.t[1], "Внимание");
  std::strcpy(w.t[2], "Норма");
  l.words[CH_W1].n = 2;
  std::strcpy(l.words[CH_W1].t[0], "Сухо");
  std::strcpy(l.words[CH_W1].t[1], "Вода!");
  static uint8_t nb[ChannelLabels::kNamesMax], wb[ChannelLabels::kWordsBlobMax];
  size_t nn = l.packNames(nb), wn = l.packWords(wb);
  CHECK(nn < ChannelLabels::kNamesMax && wn < ChannelLabels::kWordsBlobMax);
  ChannelLabels r;
  CHECK(r.unpackNames(nb, nn) && r.unpackWords(wb, wn));
  CHECK(std::string(r.name[CH_INA1_I]) == "Трюмная помпа" && std::string(r.name[CH_INA3_V]) == "Генератор");
  CHECK(r.name[CH_INA1_V][0] == 0);
  CHECK(r.words[CH_INA1_V] == w && r.words[CH_W1] == l.words[CH_W1] && r.words[CH_T1].n == 0);
  // Every channel at the limits fits (NVS blob, D111 section 13.1).
  ChannelLabels full;
  for (uint8_t i = 0; i < kChanCount; ++i) {
    std::memset(full.name[i], 'x', kChanNameMax);
    full.name[i][kChanNameMax] = 0;
  }
  CHECK_EQ(full.packNames(nb), ChannelLabels::kNamesMax);
  // Refused: truncated, bad UTF-8, falling bounds, a word too long (the stored block stays as it was).
  ChannelLabels x;
  CHECK(!x.unpackNames(nb, nn - 1));
  uint8_t bad[64] = {ChannelLabels::kNamesVersion, 1, CH_T1, 2, 0xC3, 0x28};
  CHECK(!x.unpackNames(bad, 6));
  ChannelLabels f = l;
  f.words[CH_INA1_V].b[1] = 11000;
  wn = f.packWords(wb);
  CHECK(!x.unpackWords(wb, wn));
  CHECK_EQ(x.words[CH_INA1_V].n, 0);
  // Back from 3.5.x: the old block holds the cut names (as 3.6.0 wrote it): nothing changes.
  ChannelNames old;
  old.set(CH_INA1_I, r.name[CH_INA1_I]);
  char v5[kVoltChannels - 1][kNameLen + 1] = {"House", "", ""};
  CHECK(std::string(old.of(CH_INA1_I)) == "Трюмная по");
  CHECK(!r.takeOldNames(old, v5));
  CHECK(std::string(r.name[CH_INA1_I]) == "Трюмная помпа");
  // 3.5.16 renamed ina1.i and V2 (V2..V4 live in the v5 block) and cleared nothing else: those names win.
  old.set(CH_INA1_I, "Bilge");
  std::strcpy(v5[0], "Service");
  CHECK(r.takeOldNames(old, v5));
  CHECK(std::string(r.name[CH_INA1_I]) == "Bilge" && std::string(r.name[CH_DIV2_V]) == "Service");
  CHECK(std::string(r.name[CH_INA3_V]) == "Генератор");  // 3.5.x does not know INA226 #3
  // A name cleared in 3.5.16: cleared here (the default name is shown).
  old.set(CH_INA1_I, "");
  CHECK(r.takeOldNames(old, v5));
  CHECK(r.name[CH_INA1_I][0] == 0);
}
