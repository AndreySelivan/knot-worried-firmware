// core/channel_store: what the board writes to ym-sens and reads at the next start (D111 section 13), and the
// simulation, which writes nothing (D62).
#include <cstring>
#include <string>

#include "core/channel_store.h"
#include "mem_kv_store.h"
#include "test.h"

using namespace ysens;

namespace {

// What sensors.cpp storeConfig does before it writes.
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

bool sameCh3(const ChannelConfig& a, const ChannelConfig& b) {
  uint8_t x[ChannelConfig::kPacked3Size], y[ChannelConfig::kPacked3Size];
  a.pack3(x);
  b.pack3(y);
  return std::memcmp(x, y, sizeof(x)) == 0;
}

// A board after the owner's changes on the cards: Priority, hidden, norms, INA226 #3, names and words.
struct Board {
  SensorConfig c5;
  ChannelConfig cc;
  ChannelLabels l;
  ChannelNames old;
};

Board edited() {
  Board b;
  b.cc = ChannelConfig::fromV5(b.c5);
  b.cc.init2FromV5(b.c5);
  b.cc.initPrio(b.c5, 0);
  b.cc.prio |= chBit(CH_INA2_I);
  b.cc.prio &= ~chBit(CH_DIV2_V);
  b.cc.hide |= chBit(CH_INA1_V);
  b.cc.cur[CUR_INA2].loMa = 150;  // current channels: the norm lives in cur[], not in hasLo
  b.cc.hasHi &= ~chBit(CH_T1);
  b.cc.ina3.shuntUohm = 20000;
  prepare(b.c5, b.cc);
  CHECK(b.c5.validate() == nullptr);
  CHECK(b.cc.validate(b.c5) == nullptr);
  std::strcpy(b.l.name[CH_INA2_I], "Трюмная помпа нос");  // 32 bytes, the limit
  std::strcpy(b.l.name[CH_DIV2_V], "House");
  ChannelWords& w = b.l.words[CH_INA1_V];
  w.n = 3;
  w.b[0] = 11800;
  w.b[1] = 12200;
  std::strcpy(w.t[0], "Разряжен");
  std::strcpy(w.t[1], "Внимание");
  std::strcpy(w.t[2], "Норма");
  for (uint8_t i = 0; i < kChanCountV1; ++i) b.old.set((ChanId)i, b.l.name[i]);  // as setChannelLabel leaves it
  std::strcpy(b.c5.names[0], "House");  // V2..V4 also in the v5 block
  return b;
}

void saveAll(ChannelStore& st, const Board& b) {
  CHECK(st.saveChannels(b.cc));
  CHECK(st.saveSensor(b.c5));
  CHECK(st.saveLabels(b.l));
  CHECK(st.saveOldNames(b.old));
}

// The next start: sensors.cpp begin order (v5, then the channel blocks, then names and words).
struct Started {
  SensorConfig c5;
  ChannelConfig cc;
  ChannelLoad ld;
  ChannelStore::LabelLoad ll;
  ChannelNames old;
  ChannelLabels l;
};

Started restart(MemKvStore& kv) {
  ysettings::Settings s(kv);
  s.begin();
  ChannelStore st(s);
  Started r;
  uint8_t b[SensorConfig::kPackedSize + 1];
  size_t n = sizeof(b);
  if (s.getBlob(ysettings::Key::SensorCfg, b, n)) CHECK(r.c5.unpack(b, n));
  r.ld = st.loadChannels(r.c5, 0, r.cc);
  r.ll = st.loadLabels(r.c5.names, r.old, r.l);
  return r;
}

}  // namespace

TEST(channel_store_names_words_and_settings_read_at_next_start_d111) {
  MemKvStore kv;
  {
    ysettings::Settings s(kv);
    s.begin();
    ChannelStore st(s);
    saveAll(st, edited());
  }
  Board want = edited();
  Started r = restart(kv);
  CHECK(!r.ld.dirty);
  CHECK(r.ld.notes[0] == nullptr);
  CHECK(sameCh3(r.cc, want.cc));
  CHECK(r.cc.prioOn(CH_INA2_I) && !r.cc.prioOn(CH_DIV2_V));
  CHECK((r.cc.hide & chBit(CH_INA1_V)) != 0);
  CHECK_EQ(r.cc.cur[CUR_INA2].loMa, 150);
  CHECK((r.cc.hasHi & chBit(CH_T1)) == 0);
  CHECK_EQ(r.cc.ina3.shuntUohm, 20000u);
  CHECK(!r.ll.oldBad && !r.ll.namesBad && !r.ll.wordsBad);
  CHECK(!r.ll.tookOld);  // the old 20-byte names are the cut ones: nothing taken from there
  CHECK(std::string(r.l.name[CH_INA2_I]) == want.l.name[CH_INA2_I]);
  CHECK_EQ(std::strlen(r.l.name[CH_INA2_I]), (size_t)kChanNameMax);
  CHECK(std::string(r.l.name[CH_DIV2_V]) == "House");
  CHECK(r.l.name[CH_INA1_I][0] == 0);  // not named: the default name is shown
  CHECK(r.l.words[CH_INA1_V] == want.l.words[CH_INA1_V]);
  CHECK_EQ(r.l.words[CH_T1].n, 0);
  // A second start writes nothing.
  std::map<std::string, int> before = kv.writes;
  restart(kv);
  CHECK(kv.writes == before);
}

TEST(channel_store_simulation_writes_nothing_d62) {
  MemKvStore kv;
  ysettings::Settings s(kv);
  s.begin();
  ChannelStore st(s);
  Board b = edited();
  saveAll(st, b);
  std::map<std::string, MemKvStore::Item> items = kv.items;
  std::map<std::string, int> writes = kv.writes;
  // Simulation on: Priority, norms, calibration, names and words changed on the cards; every save answers true.
  st.setSim(true);
  CHECK(st.sim());
  Board c = b;
  c.cc.prio &= ~chBit(CH_INA2_I);
  c.cc.cur[CUR_INA2].loMa = 0;
  c.cc.ina3.shuntUohm = 5000;
  c.c5.inaGainPpm += 7;
  prepare(c.c5, c.cc);
  std::strcpy(c.l.name[CH_INA2_I], "Sim name");
  c.l.words[CH_INA1_V].n = 0;
  c.old.set(CH_INA2_I, "Sim name");
  saveAll(st, c);
  CHECK(kv.writes == writes);
  CHECK(kv.items.size() == items.size());
  for (const auto& it : items) CHECK(kv.items[it.first].bytes == it.second.bytes);
  // A start during the simulation is not possible (it is off after a restart): the next start reads what was saved
  // before it.
  Started r = restart(kv);
  CHECK(sameCh3(r.cc, b.cc));
  CHECK(std::string(r.l.name[CH_INA2_I]) == b.l.name[CH_INA2_I]);
  CHECK(r.l.words[CH_INA1_V] == b.l.words[CH_INA1_V]);
  // Simulation off: saving writes again.
  st.setSim(false);
  CHECK(st.saveLabels(c.l) && st.saveOldNames(c.old));  // as setChannelLabel does
  CHECK(kv.writes["ym-sens/nm2"] == writes["ym-sens/nm2"] + 1);
  r = restart(kv);
  CHECK(std::string(r.l.name[CH_INA2_I]) == "Sim name");
}

TEST(channel_store_name_changed_by_3516_written_back_not_in_simulation_d111) {
  MemKvStore kv;
  ysettings::Settings s(kv);
  s.begin();
  ChannelStore st(s);
  Board b = edited();
  saveAll(st, b);
  // 3.5.16 renamed ina2.i in ym-sens/names (its own 20-byte block).
  b.old.set(CH_INA2_I, "Bilge");
  CHECK(st.saveOldNames(b.old));
  int nm2 = kv.writes["ym-sens/nm2"];
  ChannelStore sim(s);
  sim.setSim(true);
  SensorConfig c5 = b.c5;
  ChannelNames old;
  ChannelLabels l;
  ChannelStore::LabelLoad ll = sim.loadLabels(c5.names, old, l);
  CHECK(ll.tookOld && ll.saved);
  CHECK(std::string(l.name[CH_INA2_I]) == "Bilge");
  CHECK_EQ(kv.writes["ym-sens/nm2"], nm2);  // simulation: not written
  ChannelNames old2;
  ChannelLabels l2;
  ll = st.loadLabels(c5.names, old2, l2);
  CHECK(ll.tookOld && ll.saved);
  CHECK_EQ(kv.writes["ym-sens/nm2"], nm2 + 1);
  Started r = restart(kv);
  CHECK(!r.ll.tookOld);
  CHECK(std::string(r.l.name[CH_INA2_I]) == "Bilge");
  CHECK(std::string(r.l.name[CH_DIV2_V]) == "House");
}

TEST(channel_store_unreadable_blocks_reported_and_not_taken) {
  MemKvStore kv;
  ysettings::Settings s(kv);
  s.begin();
  ChannelStore st(s);
  saveAll(st, edited());
  kv.items["ym-sens/nm2"].bytes.pop_back();
  kv.items["ym-sens/words"].bytes[0] = 99;
  kv.items["ym-sens/names"].bytes.resize(3);
  Started r = restart(kv);
  CHECK(r.ll.oldBad && r.ll.namesBad && r.ll.wordsBad);
  CHECK(r.l.name[CH_DIV2_V][0] == 0 || std::string(r.l.name[CH_DIV2_V]) == "House");  // V2 from the v5 block
  CHECK_EQ(r.l.words[CH_INA1_V].n, 0);
  // Write failure is reported.
  kv.failSetsAfter = 0;
  CHECK(!st.saveLabels(edited().l));
  CHECK(!st.saveChannels(edited().cc));
}
