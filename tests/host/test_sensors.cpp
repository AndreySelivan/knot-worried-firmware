// Sensors without hardware: drivers against simulated bus devices, engine rules, daily summary,
// simulation scenarios.
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <map>
#include <memory>
#include <vector>

#include "core/ads1115.h"
#include "core/channels.h"
#include "core/daily_summary.h"
#include "core/ina226.h"
#include "core/onewire.h"
#include "core/sensor_config.h"
#include "core/sensor_engine.h"
#include "core/sht.h"
#include "core/sim_source.h"
#include "core/temp_slots.h"
#include "core/water.h"
#include "mem_kv_store.h"
#include "core/log_format.h"
#include "mem_seg_store.h"
#include "test.h"

using namespace ysens;
using namespace ylog;

// ---------- fake I2C devices ----------

struct FakeDevice {
  virtual ~FakeDevice() = default;
  virtual bool onWrite(const uint8_t* b, size_t n) = 0;
  virtual bool onRead(uint8_t* b, size_t n) = 0;
};

struct FakeI2c : I2cBus {
  std::map<uint8_t, FakeDevice*> devs;
  uint32_t waitedMs = 0;
  bool probe(uint8_t a) override { return devs.count(a) > 0; }
  bool write(uint8_t a, const uint8_t* b, size_t n) override { return devs.count(a) && devs[a]->onWrite(b, n); }
  bool read(uint8_t a, uint8_t* b, size_t n) override { return devs.count(a) && devs[a]->onRead(b, n); }
  void delayMs(uint32_t ms) override { waitedMs += ms; }
};

struct FakeAds : FakeDevice {
  int32_t inputUv[4] = {};
  uint16_t config = 0x8583, conversion = 0, lastStart = 0;
  uint8_t ptr = 0;
  bool onWrite(const uint8_t* b, size_t n) override {
    ptr = b[0];
    if (n == 3 && ptr == 1) {
      uint16_t v = (uint16_t)(b[1] << 8 | b[2]);
      lastStart = v;
      if (v & 0x8000) {
        uint8_t ch = (v >> 12) & 3;
        int32_t fsr = adsFullScaleUv((AdsPga)((v >> 9) & 7));
        int64_t raw = (int64_t)inputUv[ch] * 32768 / fsr;
        raw = raw > 32767 ? 32767 : raw < -32768 ? -32768 : raw;
        conversion = (uint16_t)(int16_t)raw;
      }
      config = v | 0x8000;  // conversion done at once
    }
    return true;
  }
  bool onRead(uint8_t* b, size_t n) override {
    if (n != 2) return false;
    uint16_t v = ptr == 0 ? conversion : config;
    b[0] = (uint8_t)(v >> 8);
    b[1] = (uint8_t)v;
    return true;
  }
};

struct FakeSht : FakeDevice {
  bool four;  // SHT4x
  uint16_t rawT = 0x6666, rawRh = 0x8000;
  bool badCrc = false;
  std::vector<uint8_t> out;
  explicit FakeSht(bool sht4x) : four(sht4x) {}
  void word(uint16_t w) {
    uint8_t b[2] = {(uint8_t)(w >> 8), (uint8_t)w};
    out.push_back(b[0]);
    out.push_back(b[1]);
    out.push_back((uint8_t)(shtCrc8(b, 2) ^ (badCrc ? 1 : 0)));
  }
  bool onWrite(const uint8_t* b, size_t n) override {
    out.clear();
    if (!four && n == 2 && b[0] == 0xF3 && b[1] == 0x2D) word(0x8010);
    else if (!four && n == 2 && b[0] == 0x24) { word(rawT); word(rawRh); }
    else if (four && n == 1 && b[0] == 0x89) { word(0x1234); word(0x5678); }
    else if (four && n == 1 && b[0] == 0xFD) { word(rawT); word(rawRh); }
    else return false;  // NACK an unknown command
    return true;
  }
  bool onRead(uint8_t* b, size_t n) override {
    if (out.size() < n) return false;
    memcpy(b, out.data(), n);
    return true;
  }
};

// ---------- fake 1-Wire bus with DS18B20s ----------

struct SimDs {
  uint8_t rom[8];
  int32_t milliC;
  bool converted = false;
  bool active = false;
};

struct FakeOw : OneWireBits {
  std::vector<SimDs> devs;
  enum St { Idle, RomCmd, Search, Match, Func, ReadPad } st = Idle;
  uint8_t byte = 0;
  int nbits = 0, searchBit = 0, phase = 0;
  std::vector<uint8_t> match, pad;
  size_t padBit = 0;

  static bool romBit(const SimDs& d, int i) { return (d.rom[i / 8] >> (i % 8)) & 1; }
  bool wiredAnd(bool complement) {
    bool v = true;
    for (auto& d : devs)
      if (d.active) v = v && (complement ? !romBit(d, searchBit) : romBit(d, searchBit));
    return v;
  }
  static std::vector<uint8_t> scratchpad(const SimDs& d) {
    int16_t raw = d.converted ? (int16_t)(d.milliC * 16 / 1000) : (int16_t)0x0550;
    std::vector<uint8_t> p = {(uint8_t)raw, (uint8_t)(raw >> 8), 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0};
    p[8] = crc8Maxim(p.data(), 8);
    return p;
  }
  bool reset() override {
    st = RomCmd;
    byte = 0;
    nbits = 0;
    for (auto& d : devs) d.active = true;
    return !devs.empty();
  }
  void writeBit(bool b) override {
    if (st == Search) {
      for (auto& d : devs)
        if (d.active && romBit(d, searchBit) != b) d.active = false;
      ++searchBit;
      phase = 0;
      if (searchBit == 64) st = Idle;
      return;
    }
    byte |= (uint8_t)(b << nbits);
    if (++nbits < 8) return;
    uint8_t v = byte;
    byte = 0;
    nbits = 0;
    onByte(v);
  }
  void onByte(uint8_t v) {
    if (st == RomCmd) {
      if (v == 0xF0) { st = Search; searchBit = 0; phase = 0; }
      else if (v == 0xCC) st = Func;
      else if (v == 0x55) { st = Match; match.clear(); }
    } else if (st == Match) {
      match.push_back(v);
      if (match.size() == 8) {
        for (auto& d : devs) d.active = memcmp(d.rom, match.data(), 8) == 0;
        st = Func;
      }
    } else if (st == Func) {
      if (v == 0x44) {
        for (auto& d : devs) if (d.active) d.converted = true;
        st = Idle;
      } else if (v == 0xBE) {
        pad.assign(9, 0xFF);
        for (auto& d : devs)
          if (d.active) {
            auto p = scratchpad(d);
            for (int i = 0; i < 9; ++i) pad[i] &= p[i];
          }
        padBit = 0;
        st = ReadPad;
      }
    }
  }
  bool readBit() override {
    if (st == Search) {
      if (phase == 0) { phase = 1; return wiredAnd(false); }
      phase = 2;
      return wiredAnd(true);
    }
    if (st == ReadPad && padBit < 72) {
      bool b = (pad[padBit / 8] >> (padBit % 8)) & 1;
      ++padBit;
      return b;
    }
    return true;  // pull-up
  }
  void delayMs(uint32_t) override {}
};

static SimDs ds(uint8_t serial, int32_t milliC) {
  SimDs d;
  uint8_t r[8] = {kDs18b20Family, serial, 0x5E, 0x71, 0x16, 0x03, 0x00, 0};
  r[7] = crc8Maxim(r, 7);
  memcpy(d.rom, r, 8);
  d.milliC = milliC;
  return d;
}

// ---------- drivers ----------

TEST(ads_config_word_and_scale) {
  CHECK_EQ(adsConfig(0, AdsPga::Fsr4096, AdsRate::Sps128), 0xC383);
  CHECK_EQ(adsConfig(1, AdsPga::Fsr4096, AdsRate::Sps128), 0xD383);
  CHECK_EQ(adsConfig(3, AdsPga::Fsr2048, AdsRate::Sps860), 0xF5E3);
  CHECK_EQ(adsRawToUv(32767, AdsPga::Fsr4096), 4095875);
  CHECK_EQ(adsRawToUv(-32768, AdsPga::Fsr4096), -4096000);
  CHECK_EQ(adsRawToUv(16384, AdsPga::Fsr2048), 1024000);
  CHECK_EQ(adsConversionMs(AdsRate::Sps860), 3u);
  CHECK_EQ(adsConversionMs(AdsRate::Sps128), 9u);
}

TEST(ads_reads_input_through_the_bus) {
  FakeI2c bus;
  FakeAds dev;
  bus.devs[kAdsVoltAddr] = &dev;
  Ads1115 ads(bus, kAdsVoltAddr);
  CHECK(ads.probe());
  dev.inputUv[2] = 600000;
  int32_t uv = 0;
  CHECK(ads.readUv(2, AdsPga::Fsr4096, AdsRate::Sps128, uv));
  CHECK(uv <= 600000 && uv > 600000 - 125);  // one LSB = 125 uV
  CHECK_EQ((dev.lastStart >> 12) & 7, 6);    // MUX AIN2 vs GND
  CHECK(bus.waitedMs >= 9);
  Ads1115 missing(bus, kAdsCurrentAddr);
  CHECK(!missing.probe());
  CHECK(!missing.readUv(0, AdsPga::Fsr2048, AdsRate::Sps860, uv));
}

TEST(sht_crc_and_formulas) {
  const uint8_t v[2] = {0xBE, 0xEF};
  CHECK_EQ(shtCrc8(v, 2), 0x92);  // datasheet example
  CHECK_EQ(shtTempMilliC(0), -45000);
  CHECK_EQ(shtTempMilliC(65535), 130000);
  CHECK_EQ(sht3xRhMilli(65535), 100000);
  CHECK_EQ(sht4xRhMilli(0), 0);        // -6 % clipped
  CHECK_EQ(sht4xRhMilli(65535), 100000);  // 119 % clipped
}

TEST(sht3x_detect_and_measure) {
  FakeI2c bus;
  FakeSht dev(false);
  bus.devs[0x45] = &dev;
  Sht s(bus);
  CHECK(s.detect() == ShtKind::Sht3x);
  CHECK_EQ(s.address(), 0x45);
  int32_t t = 0, rh = 0;
  CHECK(s.measure(t, rh));
  CHECK(t > 24990 && t < 25010);
  CHECK(rh > 49990 && rh < 50010);
  dev.badCrc = true;
  CHECK(!s.measure(t, rh));
}

TEST(sht4x_detect_and_measure) {
  FakeI2c bus;
  FakeSht dev(true);
  bus.devs[0x44] = &dev;
  Sht s(bus);
  CHECK(s.detect() == ShtKind::Sht4x);
  int32_t t = 0, rh = 0;
  CHECK(s.measure(t, rh));
  CHECK(rh > 56490 && rh < 56510);  // -6 + 125 * 0.5
  FakeI2c empty;
  Sht none(empty);
  CHECK(none.detect() == ShtKind::None);
  CHECK(!none.measure(t, rh));
}

TEST(onewire_crc_check_value) {
  const char* s = "123456789";
  CHECK_EQ(crc8Maxim((const uint8_t*)s, 9), 0xA1);  // CRC-8/MAXIM check value
}

TEST(onewire_search_finds_sorted_valid_roms) {
  FakeOw bus;
  bus.devs = {ds(0x90, 0), ds(0x12, 0), ds(0x55, 0)};
  SimDs bad = ds(0x33, 0);
  bad.rom[7] ^= 0xFF;  // broken ROM CRC: answers but is skipped
  bus.devs.push_back(bad);
  OneWire ow(bus);
  uint8_t roms[8][8];
  size_t n = ow.search(roms, 8);
  CHECK_EQ(n, (size_t)3);
  CHECK_EQ(roms[0][1], 0x12);
  CHECK_EQ(roms[1][1], 0x55);
  CHECK_EQ(roms[2][1], 0x90);
  FakeOw empty;
  OneWire ow2(empty);
  CHECK_EQ(ow2.search(roms, 8), (size_t)0);
}

TEST(ds18b20_convert_and_read) {
  FakeOw bus;
  bus.devs = {ds(0x10, 23500), ds(0x20, -10125)};
  OneWire ow(bus);
  Ds18b20Bus t(ow);
  uint8_t roms[8][8];
  CHECK_EQ(ow.search(roms, 8), (size_t)2);
  int32_t mc = 0;
  bool powerOn = false;
  CHECK(t.read(roms[0], mc, powerOn));
  CHECK(powerOn);  // 85 C before the first conversion
  CHECK_EQ(mc, 85000);
  CHECK(t.startConversion());
  CHECK(t.read(roms[0], mc, powerOn) && !powerOn);
  CHECK_EQ(mc, 23500);
  CHECK(t.read(roms[1], mc, powerOn));
  CHECK_EQ(mc, -10125);
  uint8_t zero[9] = {};
  CHECK(!ds18b20Decode(zero, mc, powerOn));
  uint8_t pad[9] = {0x50, 0x01, 0x4B, 0x46, 0x7F, 0xFF, 0x0C, 0x10, 0};
  pad[8] = crc8Maxim(pad, 8) ^ 1;
  CHECK(!ds18b20Decode(pad, mc, powerOn));
  FakeOw empty;
  OneWire ow2(empty);
  Ds18b20Bus t2(ow2);
  CHECK(!t2.startConversion());
}

static void romOf(uint8_t (&r)[8], uint8_t id) {
  for (uint8_t i = 0; i < 8; ++i) r[i] = 0;
  r[0] = kDs18b20Family;
  r[1] = id;
}

TEST(temp_slots_pinned_to_rom_d108) {
  RomSlots t;
  uint8_t f[8][8], slot[8];
  // No stored table: search order, as up to 3.5.11.
  romOf(f[0], 0x20); romOf(f[1], 0x50);
  CHECK(t.assign(f, 2, slot));
  CHECK_EQ(slot[0], 0); CHECK_EQ(slot[1], 1);
  CHECK(!t.assign(f, 2, slot));  // same sensors again: nothing to save
  // A new sensor with a lower ROM sorts first but takes a free number; the others keep theirs.
  romOf(f[0], 0x10); romOf(f[1], 0x20); romOf(f[2], 0x50);
  CHECK(t.assign(f, 3, slot));
  CHECK_EQ(slot[0], 2); CHECK_EQ(slot[1], 0); CHECK_EQ(slot[2], 1);
  // T1 removed: T2 and T3 stay T2 and T3 (a gap), T1 is not reused while free numbers exist.
  romOf(f[0], 0x10); romOf(f[1], 0x50);
  CHECK(!t.assign(f, 2, slot));
  CHECK_EQ(slot[0], 2); CHECK_EQ(slot[1], 1);
  // Survives a restart (pack / unpack).
  uint8_t b[RomSlots::kPackedSize];
  t.pack(b);
  RomSlots u;
  CHECK(u.unpack(b, sizeof(b)));
  CHECK(!u.assign(f, 2, slot));
  CHECK_EQ(slot[0], 2); CHECK_EQ(slot[1], 1);
  CHECK(!u.unpack(b, sizeof(b) - 1));
  b[0] = 9;
  CHECK(!u.unpack(b, sizeof(b)));
  // All 8 numbers used: a new sensor takes the number of one that is not connected now.
  RomSlots full;
  for (uint8_t i = 0; i < 8; ++i) romOf(f[i], (uint8_t)(0x30 + i));
  CHECK(full.assign(f, 8, slot));
  for (uint8_t i = 0; i < 7; ++i) romOf(f[i], (uint8_t)(0x30 + i));
  romOf(f[7], 0x99);  // 0x37 gone, 0x99 new
  CHECK(full.assign(f, 8, slot));
  CHECK_EQ(slot[7], 7);
  // All 8 numbers held by sensors absent now: a new one takes T1 (the first number not connected now).
  for (uint8_t i = 0; i < 8; ++i) romOf(f[i], (uint8_t)(0x40 + i));
  RomSlots busy;
  CHECK(busy.assign(f, 8, slot));
  uint8_t g[1][8];
  romOf(g[0], 0x77);
  uint8_t one[1];
  CHECK(busy.assign(g, 1, one));
  CHECK_EQ(one[0], 0);
  // Renumber: cleared table follows the search order again.
  busy.clear();
  CHECK(busy.assign(f, 2, slot));
  CHECK_EQ(slot[0], 0); CHECK_EQ(slot[1], 1);
}

// ---------- channels (D108) ----------

TEST(channel_config_from_v5_and_roundtrip_d108) {
  SensorConfig v5;
  v5.pumpOnMa = 1500;
  v5.pumpOffMa = 900;
  v5.applyNominal(24);
  ChannelConfig c = ChannelConfig::fromV5(v5);
  CHECK(c.validate(v5) == nullptr);
  // As in 3.5.11: both clamps and the INA226 #1 shunt are pumps with the v5 thresholds; INA226 #2 is not.
  CHECK(c.pump[CUR_CLAMP1].pump && c.pump[CUR_CLAMP2].pump && c.pump[CUR_INA1].pump && !c.pump[CUR_INA2].pump);
  CHECK_EQ(c.pump[CUR_CLAMP2].onMa, 1500);
  CHECK_EQ(c.pump[CUR_INA2].offMa, 900);
  CHECK_EQ(c.volt[0].lowMv, 21600);  // 0.9 x 24 V
  CHECK_EQ(c.volt[4].highMv, 30000);
  CHECK_EQ(c.extra, 0);
  CHECK(!c.syncFromV5(v5));
  c.extra = ChannelConfig::kIna2I | ChannelConfig::kDiv1;
  c.ina2.shuntUohm = 1500;
  c.ina2.zeroNv = -2500;
  c.ina2.gainPpm = 1010000;
  c.ina2.invert = 1;
  c.volt[1].gainPpm = 990000;
  c.pump[CUR_INA2] = {1, 2000, 1200};
  uint8_t b[ChannelConfig::kPackedSize];
  c.pack(b);
  ChannelConfig d;
  CHECK(d.unpack(b, sizeof(b)));
  CHECK_EQ(d.extra, c.extra);
  CHECK_EQ(d.ina2.shuntUohm, 1500u);
  CHECK_EQ(d.ina2.zeroNv, -2500);
  CHECK_EQ(d.ina2.invert, 1);
  CHECK_EQ(d.volt[1].gainPpm, 990000);
  CHECK_EQ(d.pump[CUR_INA2].onMa, 2000);
  CHECK(d.pump[CUR_INA2].pump == 1);
  CHECK_EQ(d.v5OnMa, 1500);
  CHECK(!d.unpack(b, sizeof(b) - 1));
  b[0] = 2;
  CHECK(!d.unpack(b, sizeof(b)));
  c.pack(b);
  b[1] = 0x40;  // unknown optional channel
  CHECK(!d.unpack(b, sizeof(b)));
}

TEST(channel_config_validation_d108) {
  SensorConfig v5;
  ChannelConfig c = ChannelConfig::fromV5(v5);
  CHECK(c.validate(v5) == nullptr);
  c.pump[CUR_CLAMP2].offMa = 2000;
  CHECK(c.validate(v5) != nullptr);
  c = ChannelConfig::fromV5(v5);
  c.volt[2].lowMv = c.volt[2].highMv;
  CHECK(c.validate(v5) != nullptr);
  c = ChannelConfig::fromV5(v5);
  // INA226 #2 at 2 mOhm: limit 40.96 A; a pump threshold above it is refused only while the channel is read.
  c.ina2.shuntUohm = 2000;
  c.pump[CUR_INA2] = {1, 45000, 1000};
  CHECK(c.validate(v5) == nullptr);
  c.extra = ChannelConfig::kIna2I;
  CHECK(c.validate(v5) != nullptr);
  c.pump[CUR_INA2].onMa = 40000;
  CHECK(c.validate(v5) == nullptr);
  c.pump[CUR_INA2].pump = 0;
  c.pump[CUR_INA2].onMa = 45000;
  CHECK(c.validate(v5) == nullptr);  // not a pump: no threshold check against the shunt
  // 48 V: no INA226 current at all (both inputs up to 36 V).
  v5.applyNominal(48);
  CHECK(c.validate(v5) != nullptr);
  c.extra = ChannelConfig::kDiv1;
  CHECK(c.validate(v5) == nullptr);
  c.ina2.shuntUohm = 50;
  CHECK(c.validate(v5) != nullptr);
}

TEST(channel_config_v5_mirror_and_sync_d108) {
  SensorConfig v5;
  ChannelConfig c = ChannelConfig::fromV5(v5);
  // Pump 1 = clamp 1: its thresholds go into the v5 block (3.5.11 after a rollback reads them there).
  c.pump[CUR_CLAMP1].onMa = 1800;
  c.pump[CUR_CLAMP1].offMa = 700;
  c.mirrorToV5(v5);
  CHECK_EQ(v5.pumpOnMa, 1800);
  CHECK_EQ(v5.pumpOffMa, 700);
  c.v5OnMa = v5.pumpOnMa;
  c.v5OffMa = v5.pumpOffMa;
  CHECK(!c.syncFromV5(v5));
  // Main pump switched to the INA226 shunt: its own thresholds and the v5 source are mirrored (D109).
  c.main = CUR_INA1;
  c.pump[CUR_INA1].onMa = 2500;
  c.mirrorToV5(v5);
  CHECK_EQ(v5.pumpOnMa, 2500);
  CHECK_EQ(v5.current1Src, kCurSrcIna);
  c.v5Src = v5.current1Src;
  // Older firmware (rollback) changed the v5 thresholds: pump 1 and clamp 2 take them, the others stay.
  c.v5OnMa = 2500;
  c.v5OffMa = v5.pumpOffMa;
  v5.pumpOnMa = 3000;
  v5.pumpOffMa = 1000;
  CHECK(c.syncFromV5(v5));
  CHECK_EQ(c.pump[CUR_INA1].onMa, 3000);
  CHECK_EQ(c.pump[CUR_CLAMP2].offMa, 1000);
  CHECK_EQ(c.pump[CUR_CLAMP1].onMa, 1800);
  CHECK(!c.syncFromV5(v5));
}

TEST(channel_ids_and_journal_sources_d108) {
  SensorConfig v5;  // pump 1 = clamp
  CHECK(std::string(chanName(CH_INA2_I)) == "ina2.i");
  CHECK(std::string(chanName(CH_T1 )) == "t1");
  CHECK(std::string(chanName((ChanId)(CH_T1 + 7))) == "t8");
  CHECK(std::string(chanName(CH_W1)) == "w1");
  CHECK_EQ(chanType(CH_SHT_T), 't');
  CHECK_EQ(chanType(CH_SHT_H), 'h');
  CHECK_EQ(chanType(CH_CLAMP2_I), 'i');
  CHECK_EQ(chanType(CH_DIV3_V), 'v');
  // Contract table (docs/SERVER_API_CHANNELS.md section 4).
  CHECK_EQ(chanSrc(CH_INA1_V, v5, true), 0x11u);
  CHECK_EQ(chanSrc(CH_DIV1_V, v5, true), 0x19u);
  CHECK_EQ(chanSrc(CH_DIV1_V, v5, false), 0x11u);
  CHECK_EQ(chanSrc(CH_INA1_V, v5, false), 0x15u);
  CHECK_EQ(chanSrc(CH_INA2_V, v5, true), 0x16u);
  CHECK_EQ(chanSrc(CH_DIV4_V, v5, true), 0x14u);
  CHECK_EQ(chanSrc(CH_CLAMP1_I, v5, true), 0x21u);
  CHECK_EQ(chanSrc(CH_INA1_I, v5, true), 0x24u);
  CHECK_EQ(chanSrc(CH_CLAMP2_I, v5, true), 0x22u);
  CHECK_EQ(chanSrc(CH_INA2_I, v5, true), 0x25u);
  v5.current1Src = kCurSrcIna;
  CHECK_EQ(chanSrc(CH_INA1_I, v5, true), 0x21u);
  CHECK_EQ(chanSrc(CH_CLAMP1_I, v5, true), 0x23u);
  CHECK_EQ(chanSrc((ChanId)(CH_T1 + 2), v5, true), 0x33u);
  CHECK_EQ(chanSrc(CH_SHT_H, v5, true), 0x41u);
  CHECK_EQ(chanSrc(CH_SHT_T, v5, true), 0x42u);
  CHECK_EQ(chanSrc(CH_W1, v5, true), 0x51u);
  // Slots and current ids agree both ways.
  for (uint8_t src : {0, 1}) {
    v5.current1Src = src;
    for (uint8_t s = 0; s < kCurrentSlots; ++s) {
      CurId k = curOfSlot(s, v5);
      if (k != kCurIds) CHECK_EQ(slotOfCur(k, v5), s);
    }
    for (uint8_t k = 0; k < kCurIds; ++k) CHECK_EQ(curOfSlot(slotOfCur((CurId)k, v5), v5), (CurId)k);
  }
}

TEST(channel_names_roundtrip_d108) {
  ChannelNames n;
  n.set(CH_INA1_I, "Помпа");
  n.set(CH_W1, "12345678901234567890");
  n.set(CH_INA3_V, "not in 3.5.x");  // ignored: the old block has no INA226 #3
  uint8_t b[ChannelNames::kPackedSize];
  n.pack(b);
  CHECK_EQ(sizeof(b), (size_t)(1 + 21 * 21));  // the 3.5.12 layout
  // Old order: index 1 = ina1.i, 20 = w1 (3.5.12..3.5.16 read it so).
  CHECK(std::string((const char*)b + 1 + 1 * 21) == "Помпа");
  CHECK(std::string((const char*)b + 1 + 20 * 21) == "12345678901234567890");
  ChannelNames m;
  CHECK(m.unpack(b, sizeof(b)));
  CHECK(std::string(m.of(CH_INA1_I)) == "Помпа");
  CHECK(std::string(m.of(CH_W1)) == "12345678901234567890");
  CHECK(m.of(CH_T1)[0] == 0);
  CHECK(m.of(CH_INA3_V)[0] == 0);
  // A 32-byte name is cut to 20 bytes on a character boundary.
  m.set(CH_T1, "Морозилка-камера");  // 31 bytes
  CHECK(std::string(m.of(CH_T1)) == "Морозилка-");  // 19 bytes: the 11th letter would split
  CHECK(!m.unpack(b, sizeof(b) - 1));
}

// ---------- config and maths ----------

TEST(sensor_config_roundtrip_and_validation) {
  SensorConfig c;
  CHECK(c.validate() == nullptr);
  c.applyNominal(24);
  CHECK_EQ(c.volt[2].lowMv, 21600);
  CHECK_EQ(c.volt[2].highMv, 30000);
  c.voltEnabled = 0x0A;  // V2, V4 (V1 forced on)
  c.currentChannels = 2;
  c.volt[1].gainPpm = 1012345;
  c.volt[1].offsetMv = -25;
  c.zeroUv[1] = 2512000;
  c.pumpLongMin = 25;
  strcpy(c.names[0], "Engine room");
  strcpy(c.names[2], "Bow thruster bank");
  uint8_t b[SensorConfig::kPackedSize];
  c.pack(b);
  SensorConfig r;
  CHECK(r.unpack(b, sizeof(b)));
  CHECK_EQ(r.voltEnabled, 0x0B);
  CHECK(r.voltOn(0) && r.voltOn(1) && !r.voltOn(2) && r.voltOn(3));
  CHECK(r.currentOn(1));
  CHECK_EQ(r.volt[1].gainPpm, 1012345);
  CHECK_EQ(r.volt[1].offsetMv, -25);
  CHECK_EQ(r.zeroUv[1], 2512000);
  CHECK_EQ(r.pumpLongMin, 25);
  CHECK(strcmp(r.names[0], "Engine room") == 0 && strcmp(r.names[2], "Bow thruster bank") == 0);
  CHECK(!r.unpack(b, sizeof(b) - 1));
  b[0] = 9;
  CHECK(!r.unpack(b, sizeof(b)));
  SensorConfig bad;
  bad.pumpOffMa = 2000;  // above the on threshold
  CHECK(bad.validate() != nullptr);
  bad = SensorConfig();
  bad.nominalV = 13;
  CHECK(bad.validate() != nullptr);
  bad.pack(b);
  CHECK(!r.unpack(b, sizeof(b)));  // invalid values are not accepted from flash either
}

TEST(sensor_conversions_and_calibration) {
  VoltChannel v;
  CHECK_EQ(calibratedMv((int64_t)600000 * kVoltageDivider, v), 12600);  // ADC 0.6 V x 21 divider
  v.gainPpm = 1010000;
  v.offsetMv = -20;
  CHECK_EQ(calibratedMv((int64_t)600000 * kVoltageDivider, v), 12706);
  CHECK_EQ(currentMa(1312500, 2500000), 10000);  // (2.625 - 2.5) V / 12.5 mV/A
  CHECK_EQ(currentMa(1250000, 2500000), 0);
  CHECK_EQ(currentMa(1187500, 2500000), 10000);  // |2V - V0|: direction does not matter
  CHECK_EQ(calibratedMv(12600000, VoltChannel()), 12600);
  int32_t s[4] = {1253900, 1254100, 1254000, 1254000};
  int32_t z = 0;
  CHECK(zeroFromSamples(s, 4, z));
  CHECK_EQ(z, 2508000);
  int32_t far[1] = {1400000};
  CHECK(!zeroFromSamples(far, 1, z));
  CHECK(!zeroFromSamples(s, 0, z));
  int32_t g = 0;
  CHECK(gainFromReference(12600000, 12726, 0, g));  // terminal 12.6 V, multimeter 12.726 V
  CHECK_EQ(g, 1010000);
  CHECK(gainFromReference(12600000, 12706, -20, g) && g == 1010000);
  CHECK(!gainFromReference(12600000, 20000, 0, g));  // gain 1.59: implausible
  CHECK(!gainFromReference(420000, 420, 0, g));      // below 1 V
}

// ---------- engine ----------

struct Captured {
  std::vector<LogEventInput> ev;
  static void sink(void* ctx, const LogEventInput& e) { static_cast<Captured*>(ctx)->ev.push_back(e); }
  size_t count(uint8_t type) const {
    size_t n = 0;
    for (auto& e : ev) n += e.type == type;
    return n;
  }
  const LogEventInput* last(uint8_t type) const {
    for (auto it = ev.rbegin(); it != ev.rend(); ++it)
      if (it->type == type) return &*it;
    return nullptr;
  }
};

static int32_t uvForMv(int32_t mv) { return (int32_t)((int64_t)mv * 1000 / kVoltageDivider); }
static int32_t uvForMa(int32_t ma) { return (int32_t)((kZeroNominalUv + (int64_t)ma * 25 / 2) / 2); }

TEST(engine_presence_events) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.presence(SRC_DEV_ADS_V, false, 0);
  e.presence(SRC_DEV_ADS_V, false, 1000);  // still missing: no second event
  e.presence(SRC_DEV_SHT, false, 0);
  CHECK_EQ(c.count(EV_SENSOR_MISSING), (size_t)2);
  CHECK_EQ(c.ev[0].severity, SEV_WARN);
  CHECK_EQ(c.ev[1].severity, SEV_INFO);  // humidity sensor is optional
  CHECK_EQ(c.ev[1].source, SRC_DEV_SHT);
  e.presence(SRC_DEV_ADS_V, true, 2000);
  e.presence(SRC_DEV_ADS_V, true, 31000);  // 29 s of work: not yet "connected"
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)0);
  e.presence(SRC_DEV_ADS_V, true, 32000);  // 30 s
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)1);
  CHECK(e.presenceOf(SRC_DEV_ADS_V) == Presence::Present);
  e.voltage(0, uvForMv(12600), 32000);
  CHECK(e.volt(0).valid);
  e.presence(SRC_DEV_ADS_V, false, 33000);
  e.presence(SRC_DEV_ADS_V, false, 62000);  // 29 s silent: tolerated
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)0);
  e.presence(SRC_DEV_ADS_V, true, 62500);  // answers again: the count restarts
  e.presence(SRC_DEV_ADS_V, false, 63000);
  e.presence(SRC_DEV_ADS_V, false, 92000);
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)0);
  e.presence(SRC_DEV_ADS_V, false, 93000);  // 30 s of continuous silence
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)1);
  CHECK(!e.volt(0).valid);
  e.presence(SRC_TEMP + 1, true, 0);  // a second DS18B20 present from the start: silent
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)1);
  Captured c2;
  SensorEngine quiet(Captured::sink, &c2);
  quiet.reset(true, false);
  quiet.presence(SRC_DEV_ADS_I, false, 0);
  CHECK(c2.ev.empty());
}

// Lost / found of one sensor: the same event at most once per 10 min; a change hidden by the pause
// is written when the pause ends, if it still holds.
TEST(engine_presence_same_event_pause_10_min) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  uint64_t t = 0;
  auto run = [&](bool ok, uint64_t ms) {
    for (uint64_t end = t + ms; t < end; t += 1000) e.presence(SRC_DEV_ADS_V, ok, t);
  };
  run(true, 5000);
  run(false, 31000);  // lost at 35 s
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)1);
  run(true, 31000);   // found at 66 s
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)1);
  run(false, 31000);  // lost again at 97 s: within 10 min of the first LOST
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)1);
  CHECK(e.presenceOf(SRC_DEV_ADS_V) == Presence::Lost);
  run(false, 600000 - 97000 + 35000 - 1000);  // until just before 35 s + 10 min
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)1);
  run(false, 2000);
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)2);  // still lost: written when the pause ends
  // Lost and back within the pause: nothing written, the log still says "connected".
  Captured c2;
  SensorEngine f(Captured::sink, &c2);
  f.reset(false, true);
  t = 0;
  auto run2 = [&](bool ok, uint64_t ms) {
    for (uint64_t end = t + ms; t < end; t += 1000) f.presence(SRC_TEMP, ok, t);
  };
  run2(true, 1000);
  run2(false, 31000);
  run2(true, 31000);
  run2(false, 31000);
  run2(true, 700000);
  CHECK_EQ(c2.count(EV_SENSOR_LOST), (size_t)1);
  CHECK_EQ(c2.count(EV_SENSOR_FOUND), (size_t)1);
  CHECK(f.presenceOf(SRC_TEMP) == Presence::Present);
}

// A sensor that answers 3 s, then not 3 s: no lost / found at all, one SENSOR_UNSTABLE per hour.
TEST(engine_flapping_sensor_unstable_once_per_hour) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  for (uint64_t t = 0; t < 2 * 3600000ULL + 10000; t += 1000) e.presence(SRC_DEV_ADS_V, (t / 3000) % 2 == 0, t);
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)0);
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)0);
  CHECK_EQ(c.count(EV_SENSOR_UNSTABLE), (size_t)2);
  const LogEventInput* u = c.last(EV_SENSOR_UNSTABLE);
  CHECK(u->source == SRC_DEV_ADS_V && u->severity == SEV_WARN);
  CHECK(getU32(u->data) >= 1190 && getU32(u->data) <= 1201);  // a change every 3 s for an hour
  // One short dropout in an hour is not "unstable".
  Captured c2;
  SensorEngine f(Captured::sink, &c2);
  f.reset(false, true);
  for (uint64_t t = 0; t < 2 * 3600000ULL; t += 1000) f.presence(SRC_DEV_SHT, !(t >= 60000 && t < 65000), t);
  CHECK(c2.ev.empty());
}

TEST(engine_voltage_recording_rules) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.voltage(0, uvForMv(12600), 1000);
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);
  CHECK(c.ev[0].flags & LF_REFERENCE);
  CHECK_EQ(c.ev[0].source, SRC_VOLT);
  CHECK(c.ev[0].valueI32() >= 12599 && c.ev[0].valueI32() <= 12600);
  CHECK_EQ(c.ev[0].data[4], MET_VOLTAGE);
  e.voltage(0, uvForMv(12750), 20000);  // 150 mV: below the 0.2 V step (D100)
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);
  e.voltage(0, uvForMv(12820), 30000);  // step reached but the 60 s gap is not over
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);
  e.voltage(0, uvForMv(12820), 61000);  // gap over, deviation still there
  CHECK_EQ(c.count(EV_VALUE), (size_t)2);
  CHECK(!(c.ev[1].flags & LF_REFERENCE));
  e.voltage(1, uvForMv(12000), 12000);  // V2 disabled by default
  CHECK_EQ(c.count(EV_VALUE), (size_t)2);
  CHECK(!e.volt(1).valid);
  SensorConfig cfg;
  cfg.voltEnabled = 0x03;
  e.configure(cfg);
  e.voltage(1, uvForMv(12000), 13000);
  CHECK_EQ(c.count(EV_VALUE), (size_t)3);
  CHECK_EQ(c.ev.back().source, SRC_VOLT + 1);
}

TEST(engine_temperature_step_half_degree) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.temperature(0, 21000, 0);
  e.temperature(0, 21400, 20000);
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);
  e.temperature(0, 21500, 30000);  // step reached, the 60 s gap not over
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);
  e.temperature(0, 21500, 60000);
  CHECK_EQ(c.count(EV_VALUE), (size_t)2);
  CHECK_EQ(c.ev.back().data[5], UNIT_C);
}

static void feedCurrent(SensorEngine& e, int32_t ma, uint64_t fromMs, uint64_t toMs) {
  for (uint64_t t = fromMs; t < toMs; t += 100) e.current(0, uvForMa(ma), t);
}

TEST(engine_pump_on_off_with_delays_and_hysteresis) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.humidity(55000, 24000, 0);
  feedCurrent(e, 0, 0, 1000);
  feedCurrent(e, 3000, 1000, 1500);  // 0.5 s spike: not a start
  feedCurrent(e, 0, 1500, 2000);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)0);
  e.humidity(57000, 24000, 2000);  // 2 %RH more than the reference: written next to PUMP_ON
  feedCurrent(e, 1200, 2000, 2900);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)0);  // 0.9 s above 1.0 A
  feedCurrent(e, 1200, 2900, 3100);          // 1.0 s
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)1);
  CHECK(e.pump(0).running);
  CHECK_EQ(c.last(EV_PUMP_ON)->source, SRC_CURRENT);
  CHECK_EQ(c.ev.back().type, EV_VALUE);  // humidity next to the pump event
  CHECK_EQ(c.ev.back().source, SRC_HUMIDITY);
  CHECK_EQ(c.ev.back().valueI32(), 57000);
  feedCurrent(e, 9000, 3100, 30000);
  feedCurrent(e, 800, 30000, 40000);  // between off (0.6 A) and on (1.0 A): keeps running
  CHECK(e.pump(0).running);
  feedCurrent(e, 500, 40000, 41900);
  CHECK(e.pump(0).running);           // 1.9 s below: not yet
  feedCurrent(e, 500, 41900, 42100);
  CHECK(!e.pump(0).running);          // 2 s below 0.6 A
  const LogEventInput* off = c.last(EV_PUMP_OFF);
  CHECK(off != nullptr);
  if (!off) return;
  CHECK_EQ(getU32(off->data), 38u);   // 2.0 s .. 40.0 s
  CHECK_EQ(getU16(off->data + 4), 900);  // peak 9.00 A
  ysum::DayRecord d = e.day().current();
  CHECK_EQ(d.pumpCount[0], 1);
  CHECK_EQ(d.pumpSec[0], 38u);
}

// Defaults (D76): on above 1.0 A held 1 s, off below 0.6 A held 2 s, the same for the built-in ADC.
// Noise around the threshold does not start or stop the pump.
TEST(engine_pump_default_thresholds_and_noise) {
  SensorConfig def;
  CHECK_EQ(def.pumpOnMa, 1000);
  CHECK_EQ(def.pumpOffMa, 600);
  CHECK_EQ(def.pumpOnMs, 1000);
  CHECK_EQ(def.pumpOffMs, 2000);
  CHECK_EQ(def.pumpOnMaInt, 1000);
  CHECK_EQ(def.pumpOffMaInt, 600);
  CHECK(def.validate() == nullptr);
  for (bool internal : {false, true}) {
    Captured c;
    SensorEngine e(Captured::sink, &c);
    e.reset(false, true);
    e.setCurrentInternal(0, internal);
    // Empty wire with +-1 A noise: 0.8 s above 1 A, then 0.2 s low, for 2 minutes.
    for (uint64_t t = 0; t < 120000; t += 100) e.current(0, uvForMa(t % 1000 < 800 ? 1400 : 200), t);
    CHECK_EQ(c.count(EV_PUMP_ON), (size_t)0);
    feedCurrent(e, 5000, 120000, 125000);
    CHECK(e.pump(0).running);
    // Running pump with dips: 1.5 s below 0.6 A, then 0.5 s up, for a minute.
    for (uint64_t t = 125000; t < 185000; t += 100) e.current(0, uvForMa(t % 2000 < 1500 ? 300 : 3000), t);
    CHECK(e.pump(0).running);
    CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)0);
    feedCurrent(e, 0, 185000, 188000);
    CHECK(!e.pump(0).running);
    CHECK_EQ(c.count(EV_PUMP_ON), (size_t)1);
    CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)1);
  }
}

TEST(engine_pump_long_run_once) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig cfg;
  cfg.pumpLongMin = 2;
  e.configure(cfg);
  feedCurrent(e, 5000, 0, 119000);
  CHECK_EQ(c.count(EV_PUMP_LONG_RUN), (size_t)0);
  feedCurrent(e, 5000, 119000, 200000);
  CHECK_EQ(c.count(EV_PUMP_LONG_RUN), (size_t)1);
  CHECK_EQ(c.last(EV_PUMP_LONG_RUN)->severity, SEV_ALARM);
  CHECK_EQ(c.last(EV_PUMP_LONG_RUN)->valueI32(), 2);
}

TEST(engine_lost_current_sensor_aborts_run_without_pump_off) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.presence(SRC_DEV_ADS_I, true, 0);
  feedCurrent(e, 5000, 0, 2000);
  CHECK(e.pump(0).running);
  e.presence(SRC_DEV_ADS_I, false, 2000);
  e.presence(SRC_DEV_ADS_I, false, 20000);
  CHECK(e.pump(0).running);  // a short dropout keeps the run
  e.presence(SRC_DEV_ADS_I, false, 32000);
  CHECK(!e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)0);
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)1);
}

TEST(engine_alarm_needs_10s_and_has_hysteresis) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  for (uint64_t t = 0; t < 5000; t += 1000) e.voltage(0, uvForMv(15500), t);  // 5 s above 15 V
  e.voltage(0, uvForMv(14000), 5000);
  for (uint64_t t = 6000; t < 16000; t += 1000) e.voltage(0, uvForMv(15500), t);
  CHECK_EQ(c.count(EV_ALARM_RAISED), (size_t)0);
  e.voltage(0, uvForMv(15500), 16000);
  CHECK_EQ(c.count(EV_ALARM_RAISED), (size_t)1);
  CHECK(c.last(EV_ALARM_RAISED)->flags & LF_THRESHOLD);
  CHECK(e.alarmActive(SRC_VOLT));
  for (uint64_t t = 17000; t < 40000; t += 1000) e.voltage(0, uvForMv(14950), t);  // inside hysteresis
  CHECK_EQ(c.count(EV_ALARM_CLEARED), (size_t)0);
  for (uint64_t t = 40000; t <= 50000; t += 1000) e.voltage(0, uvForMv(14800), t);
  CHECK_EQ(c.count(EV_ALARM_CLEARED), (size_t)1);
  CHECK(!e.alarmActive(SRC_VOLT));
  for (uint64_t t = 60000; t <= 71000; t += 1000) e.voltage(0, uvForMv(10000), t);  // below 10.8 V
  CHECK_EQ(c.count(EV_ALARM_RAISED), (size_t)2);
}

TEST(engine_out_of_range_events_once) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.voltage(0, 4050000, 0);
  e.voltage(0, 4060000, 1000);
  CHECK_EQ(c.count(EV_SENSOR_RANGE), (size_t)1);
  CHECK(!e.volt(0).valid);
  CHECK_EQ(c.count(EV_VALUE), (size_t)0);
  e.voltage(0, uvForMv(12600), 2000);
  CHECK(e.volt(0).valid);
  e.voltage(0, 4050000, 3000);
  CHECK_EQ(c.count(EV_SENSOR_RANGE), (size_t)1);  // same sensor again within 10 min: not written
  e.voltage(0, uvForMv(12600), 4000);
  e.voltage(0, 4050000, 601000);
  CHECK_EQ(c.count(EV_SENSOR_RANGE), (size_t)2);
  feedCurrent(e, 58000, 0, 1100);  // saturated current sensor: pump still counted as running
  CHECK_EQ(c.count(EV_SENSOR_RANGE), (size_t)3);
  CHECK(e.pump(0).running);
}

TEST(engine_humidity_reference_once_and_sim_flag) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(true, false);
  e.humidity(61000, 24500, 0);
  e.humidity(75000, 24500, 60000);
  CHECK_EQ(c.count(EV_VALUE), (size_t)2);  // humidity + enclosure temperature, references
  for (auto& ev : c.ev) CHECK((ev.flags & LF_SIM) && (ev.flags & LF_REFERENCE));
  CHECK_EQ(e.day().current().flags & ysum::DF_SIM, ysum::DF_SIM);
  CHECK_EQ(e.day().current().rhMax, 75);
}

TEST(engine_debug_current_values_by_half_amp) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.current(0, uvForMa(0), 0);
  e.current(0, uvForMa(300), 20000);
  e.current(0, uvForMa(600), 40000);  // step reached, the 60 s gap not over
  CHECK_EQ(c.count(EV_DEBUG_VALUE), (size_t)1);
  e.current(0, uvForMa(600), 60000);
  CHECK_EQ(c.count(EV_DEBUG_VALUE), (size_t)2);
  CHECK(isDebugType(EV_DEBUG_VALUE));
  CHECK(!storedInProfile(EV_DEBUG_VALUE, PROFILE_WORK));
  CHECK(storedInProfile(EV_DEBUG_VALUE, PROFILE_DEBUG));
  CHECK(storedInProfile(EV_PUMP_ON, PROFILE_WORK));
  CHECK(!storedInProfile(EV_WIFI_LOST, PROFILE_WORK));
}

// Work profile (default): only what the owner needs; debug profile: everything (D75).
TEST(log_profiles_classes) {
  const uint8_t work[] = {EV_BOOT, EV_PUMP_ON, EV_PUMP_OFF, EV_PUMP_LONG_RUN, EV_VALUE, EV_SENSOR_MISSING,
                          EV_SENSOR_LOST, EV_SENSOR_FOUND, EV_SENSOR_RANGE, EV_WATER_ON, EV_WATER_OFF,
                          EV_SENSOR_UNSTABLE, EV_RTC_FAULT, EV_RTC_MISSING, EV_TIME_ANCHOR, EV_ALARM_RAISED,
                          EV_ALARM_CLEARED, EV_LOG_CLEARED, EV_FACTORY_RESET, EV_LOG_OVERWRITTEN_UNSENT,
                          EV_LOG_DROPPED, EV_NO_VOLTAGE, EV_VOLTAGE_BACK,
                          // update results are work class since 3.5.0 (D93)
                          EV_OTA_APPLIED, EV_OTA_CONFIRMED, EV_OTA_ROLLED_BACK, EV_OTA_REJECTED, EV_WATCHDOG_RESET,
                          EV_SERVER_BLOCKED, EV_SERVER_UNBLOCKED};  // D102
  const uint8_t debug[] = {EV_WIFI_CONNECTED, EV_WIFI_LOST, EV_AP_ON, EV_AP_OFF, EV_DEBUG_VALUE,
                           EV_SERVER_CONNECTED, EV_SERVER_LOST, EV_OTA_STARTED, EV_SETTINGS_CHANGED, EV_TIME_SYNCED,
                           EV_TIME_SET_BY_USER, EV_RTC_DETECTED, EV_CALIBRATED, EV_SETTINGS_SCHEMA_NEWER,
                           EV_SETTINGS_MIGRATED, EV_SIM_ON, EV_SIM_OFF, EV_SELF_TEST};
  for (uint8_t t : work) {
    CHECK(!isDebugType(t));
    CHECK(storedInProfile(t, PROFILE_WORK) && storedInProfile(t, PROFILE_DEBUG));
  }
  for (uint8_t t : debug) {
    CHECK(isDebugType(t));
    CHECK(!storedInProfile(t, PROFILE_WORK) && storedInProfile(t, PROFILE_DEBUG));
  }
  // Only the first time anchor of a boot in the work profile; all of them in debug.
  CHECK(storedInProfile(EV_TIME_ANCHOR, PROFILE_WORK, false));
  CHECK(!storedInProfile(EV_TIME_ANCHOR, PROFILE_WORK, true));
  CHECK(storedInProfile(EV_TIME_ANCHOR, PROFILE_DEBUG, true));
  CHECK(storedInProfile(EV_PUMP_ON, PROFILE_WORK, true));
  CHECK(!storedInProfile(EV_WIFI_LOST, PROFILE_WORK, false));
}

// docs/EVENT_TYPES.json: every type has the class the firmware uses.
TEST(event_types_json_classes_match_firmware) {
  std::string f = __FILE__;
  std::ifstream in(f.substr(0, f.rfind("tests/host/")) + "docs/EVENT_TYPES.json");
  std::stringstream ss;
  ss << in.rdbuf();
  std::string j = ss.str();
  size_t types = j.find("\"event_types\"");
  CHECK(types != std::string::npos);
  size_t n = 0;
  bool seenUnstable = false;
  for (size_t p = j.find("\"code\":", types); p != std::string::npos; p = j.find("\"code\":", p + 1)) {
    int code = std::atoi(j.c_str() + p + 7);
    size_t cl = j.find("\"class\": \"", p);
    CHECK(cl != std::string::npos);
    bool dbg = j.compare(cl + 10, 5, "debug") == 0;
    CHECK(dbg || j.compare(cl + 10, 4, "work") == 0);
    if (dbg != isDebugType((uint8_t)code)) std::printf("  class mismatch for type %d\n", code);
    CHECK_EQ(dbg, isDebugType((uint8_t)code));
    seenUnstable |= code == EV_SENSOR_UNSTABLE;
    ++n;
  }
  CHECK(seenUnstable);
  CHECK_EQ(n, (size_t)50);  // + WATCHDOG_RESET (3.5.2), SERVER_BLOCKED / UNBLOCKED (3.5.8), STORAGE_FAULT, CRASH_DUMP (3.6.2)
}

// ---------- daily summary ----------

TEST(summary_record_roundtrip_and_crc) {
  ysum::DayRecord r;
  r.flags = ysum::DF_SIM;
  r.day = 20401;
  r.pumpCount[0] = 17;
  r.pumpSec[0] = 1234;
  r.vMinMv = 12150;
  r.vMaxMv = 13900;
  r.rhAvg = 63;
  r.rhMax = 80;
  r.tMin = -3;
  r.tMax = 27;
  r.waterCount = 3;
  r.waterSec = 4321;
  uint8_t b[40];
  r.pack(b);
  ysum::DayRecord q;
  CHECK(q.unpack(b, sizeof(b)));
  CHECK_EQ(q.day, 20401u);
  CHECK_EQ(q.pumpCount[0], 17);
  CHECK_EQ(q.pumpSec[0], 1234u);
  CHECK_EQ(q.vMinMv, 12150);
  CHECK_EQ(q.tMin, -3);
  CHECK_EQ(q.rhMax, 80);
  b[9] ^= 1;
  CHECK(!q.unpack(b, sizeof(b)));
}

TEST(summary_accumulator_days_and_unknown_time) {
  ysum::DayAccumulator a;
  ysum::DayRecord closed;
  a.addPumpRun(0, 30);  // before the time is known
  a.addV1(12500);
  CHECK(!a.roll(0, 0, closed));
  const uint32_t day = 20401, t0 = day * 86400;
  CHECK(!a.roll(t0 + 3600, 2, closed));  // first known time: the day gets its date
  CHECK_EQ(a.day(), day);
  a.addV1(13800);
  a.addT1(-2600);
  a.addT1(18400);
  a.addHumidity(60400);
  a.addHumidity(70000);
  a.addPumpRun(1, 12);
  CHECK(!a.roll(t0 + 86399, 2, closed));
  CHECK(a.roll(t0 + 86400 + 5, 0, closed));
  CHECK_EQ(closed.day, day);
  CHECK_EQ(closed.pumpCount[0], 1);
  CHECK_EQ(closed.pumpSec[0], 30u);
  CHECK_EQ(closed.pumpCount[1], 1);
  CHECK_EQ(closed.vMinMv, 12500);
  CHECK_EQ(closed.vMaxMv, 13800);
  CHECK_EQ(closed.tMin, -3);
  CHECK_EQ(closed.tMax, 18);
  CHECK_EQ(closed.rhAvg, 65);
  CHECK_EQ(closed.rhMax, 70);
  CHECK(closed.flags & ysum::DF_UNTRUSTED);
  ysum::DayRecord fresh = a.current();
  CHECK_EQ(fresh.day, day + 1);
  CHECK_EQ(fresh.vMinMv, ysum::kNoMv);
  CHECK_EQ(fresh.rhAvg, ysum::kNoRh);
  CHECK(!a.roll(t0 + 3600, 2, closed));  // clock went back: no new day
}

TEST(summary_state_save_restore) {
  ysum::DayAccumulator a;
  ysum::DayRecord closed;
  a.roll(20401u * 86400, 2, closed);
  a.addPumpRun(0, 40);
  a.addV1(12000);
  a.addHumidity(50000);
  uint8_t s[ysum::DayAccumulator::kStateSize];
  a.save(s, false);
  ysum::DayAccumulator b;
  CHECK(b.restore(s, sizeof(s)));
  ysum::DayRecord r = b.current();
  CHECK_EQ(r.day, 20401u);
  CHECK_EQ(r.pumpSec[0], 40u);
  CHECK_EQ(r.vMinMv, 12000);
  CHECK_EQ(r.rhAvg, 50);
  CHECK(r.flags & ysum::DF_INCOMPLETE);  // hourly save: the rest of the hour may be lost
  a.save(s, true);
  ysum::DayAccumulator c;
  CHECK(c.restore(s, sizeof(s)));
  CHECK(!(c.current().flags & ysum::DF_INCOMPLETE));
  s[5] ^= 1;
  CHECK(!c.restore(s, sizeof(s)));
}

TEST(summary_log_files_ring_and_torn_tail) {
  MemSegStore st(1 << 20);
  ysum::SummaryLog log(st);
  CHECK(log.begin());
  ysum::DayRecord r;
  for (uint32_t d = 0; d < ysum::SummaryLog::kPerFile + 2; ++d) {
    r.day = 1000 + d;
    CHECK(log.append(r));
  }
  CHECK_EQ(st.files.size(), (size_t)2);
  CHECK_EQ(log.count(), ysum::SummaryLog::kPerFile + 2);
  std::vector<ysum::DayRecord> all;
  log.readAll(all);
  CHECK_EQ(all.size(), (size_t)ysum::SummaryLog::kPerFile + 2);
  CHECK_EQ(all.front().day, 1000u);
  CHECK_EQ(all.back().day, 1000u + ysum::SummaryLog::kPerFile + 1);
  st.tearNextWriteAt = 10;  // power cut in the middle of a record
  r.day = 5000;
  CHECK(!log.append(r));
  ysum::SummaryLog again(st);
  CHECK(again.begin());
  r.day = 5001;
  CHECK(again.append(r));
  CHECK_EQ(st.files.size(), (size_t)3);  // a torn file is never appended to
  again.readAll(all);
  CHECK_EQ(all.back().day, 5001u);
  CHECK_EQ(all.size(), (size_t)ysum::SummaryLog::kPerFile + 3);
}

TEST(summary_log_keeps_at_most_30_files) {
  MemSegStore st(1 << 24);
  ysum::SummaryLog log(st);
  log.begin();
  ysum::DayRecord r;
  uint32_t total = ysum::SummaryLog::kPerFile * (ysum::SummaryLog::kMaxFiles + 1);
  for (uint32_t d = 0; d < total; ++d) {
    r.day = d;
    log.append(r);
  }
  CHECK_EQ(st.files.size(), (size_t)ysum::SummaryLog::kMaxFiles);
  std::vector<ysum::DayRecord> all;
  log.readAll(all);
  CHECK_EQ(all.front().day, ysum::SummaryLog::kPerFile);  // oldest year dropped
  CHECK_EQ(log.count(), (uint32_t)all.size());
}

// ---------- simulation ----------

TEST(sim_scenarios_by_name) {
  uint8_t s = 9;
  CHECK(simScenarioFromName("longrun", s) && s == SIM_LONGRUN);
  CHECK(simScenarioFromName("faults", s) && s == SIM_FAULTS);
  CHECK(!simScenarioFromName("storm", s));
  CHECK(std::strcmp(simScenarioName(SIM_NORMAL), "normal") == 0);
}

// Ten simulated minutes through the engine, as t_sens would run them.
static void runSim(SensorEngine& e, SimSource& sim, uint64_t ms) {
  SimFrame f;
  for (uint64_t t = 0; t <= ms; t += 100) {
    sim.frame(t, f);
    e.current(0, f.currentUv[0], t);
    if (t % 1000 == 0) {
      e.presence(SRC_TEMP, f.tempOk[0], t);
      for (uint8_t ch = 0; ch < kVoltChannels; ++ch) e.voltage(ch, f.voltUv[ch], t);
      if (f.tempOk[0]) e.temperature(0, f.milliC[0], t);
      if (t % 10000 == 0) e.humidity(f.rhMilli, f.shtMilliC, t);
    }
  }
}

TEST(sim_normal_runs_pump_every_3_minutes) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(true, false);
  SimSource sim;
  sim.start(SIM_NORMAL, 0);
  runSim(e, sim, 600000);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)4);   // at 20, 200, 380, 560 s
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)4);  // the last one at 591 s
  const LogEventInput* off = c.last(EV_PUMP_OFF);
  CHECK(getU32(off->data) >= 29 && getU32(off->data) <= 31);
  for (auto& ev : c.ev) CHECK(ev.flags & LF_SIM);
  CHECK_EQ(c.count(EV_SENSOR_RANGE), (size_t)0);
  CHECK_EQ(c.count(EV_ALARM_RAISED), (size_t)0);
  // Pump current reading follows the simulated zero offset: 2.5 mV -> +0.4 A before calibration.
  int32_t idle[20];
  SimFrame f;
  for (int i = 0; i < 20; ++i) {
    sim.frame(60000 + i * 100, f);
    idle[i] = f.currentUv[0];
  }
  int32_t zero = 0;
  CHECK(zeroFromSamples(idle, 20, zero));
  CHECK(zero > kZeroNominalUv + kSimZeroOffsetUv - 200 && zero < kZeroNominalUv + kSimZeroOffsetUv + 200);
}

TEST(sim_longrun_and_faults) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(true, false);
  SimSource sim;
  sim.start(SIM_LONGRUN, 0);
  runSim(e, sim, 700000);
  CHECK_EQ(c.count(EV_PUMP_LONG_RUN), (size_t)1);
  Captured c2;
  SensorEngine f(Captured::sink, &c2);
  f.reset(true, false);
  SensorConfig cfg;
  cfg.voltEnabled = 0x03;
  f.configure(cfg);
  sim.start(SIM_FAULTS, 0);
  runSim(f, sim, 300000);
  CHECK(c2.count(EV_SENSOR_RANGE) >= 1);
  CHECK_EQ(c2.count(EV_SENSOR_LOST), (size_t)1);   // DS18B20 drops out at 100 s (written at 130 s)
  CHECK_EQ(c2.count(EV_SENSOR_FOUND), (size_t)1);  // and comes back at 160 s (written at 190 s)
  CHECK(c2.count(EV_ALARM_RAISED) >= 1);           // V2 at 16 V
}

// ---------- v3.1: INA226, current sources (D66) ----------

struct FakeIna : FakeDevice {
  uint16_t regs[256] = {};
  uint8_t ptr = 0;
  FakeIna() {
    regs[0x00] = 0x4127;  // reset value
    regs[0xFE] = kInaManufacturerId;
    regs[0xFF] = kInaDieId;
  }
  bool onWrite(const uint8_t* b, size_t n) override {
    ptr = b[0];
    if (n == 3) regs[ptr] = (uint16_t)(b[1] << 8 | b[2]);
    return true;
  }
  bool onRead(uint8_t* b, size_t n) override {
    if (n != 2) return false;
    b[0] = (uint8_t)(regs[ptr] >> 8);
    b[1] = (uint8_t)regs[ptr];
    return true;
  }
};

TEST(ina226_detect_configure_read) {
  CHECK_EQ(kInaConfig, 0x4527);  // shunt and bus, continuous (D106)
  FakeI2c bus;
  FakeIna dev;
  bus.devs[kInaAddr] = &dev;
  Ina226 ina(bus);
  CHECK(ina.begin());
  CHECK_EQ(dev.regs[0], 0x4527);
  dev.regs[0x02] = 10088;  // 12.610 V
  int32_t uv = 0;
  CHECK(ina.readBusUv(uv));
  CHECK_EQ(uv, 12610000);
  // Shunt register: signed, 2.5 uV per step; the limits count as saturated.
  bool sat = true;
  int32_t nv = 0;
  dev.regs[0x01] = 2000;  // 5 mV = 0.5 A on 10 mOhm
  CHECK(ina.readShuntNv(nv, sat) && nv == 5000000 && !sat);
  dev.regs[0x01] = (uint16_t)(int16_t)-400;  // reversed terminals: -1 mV
  CHECK(ina.readShuntNv(nv, sat) && nv == -1000000 && !sat);
  dev.regs[0x01] = 0x7FFF;
  CHECK(ina.readShuntNv(nv, sat) && sat && nv == 81917500);
  dev.regs[0x01] = 0x8000;
  CHECK(ina.readShuntNv(nv, sat) && sat && nv == -kInaShuntFullNv);
  dev.regs[0xFF] = 0x2261;  // die revision 1 (MJKDZ module): same chip
  CHECK(ina.begin());
  dev.regs[0xFF] = 0x1234;  // another chip at 0x40
  CHECK(!ina.begin());
  FakeI2c empty;
  Ina226 none(empty);
  CHECK(!none.begin());
}

TEST(engine_bus_voltage_and_limits) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.voltageBus(0, 12610000, 0);
  CHECK_EQ(e.volt(0).value, 12610);
  CHECK(c.ev[0].flags & LF_REFERENCE);
  e.voltageBus(0, 37000000, 1000);  // above the INA226 36 V range
  CHECK_EQ(c.count(EV_SENSOR_RANGE), (size_t)1);
  e.voltage(0, 3400000, 2000);  // divider: ADC input above 3.3 V
  CHECK_EQ(c.count(EV_SENSOR_RANGE), (size_t)1);  // still out of range: no repeat
  e.voltage(0, uvForMv(12600), 3000);
  CHECK(e.volt(0).valid);
  e.presence(SRC_DEV_INA, false, 3000);
  CHECK_EQ(c.last(EV_SENSOR_MISSING)->severity, SEV_INFO);  // the divider stands in for it
}

TEST(engine_internal_adc_uses_its_own_thresholds) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig cfg;
  cfg.pumpOnMa = 1500;
  cfg.pumpOffMa = 800;
  cfg.pumpOnMs = 500;
  cfg.pumpOffMs = 1000;
  cfg.pumpOnMaInt = 3000;
  cfg.pumpOffMaInt = 1500;
  e.configure(cfg);
  e.setCurrentInternal(0, true);
  feedCurrent(e, 2000, 0, 2000);  // 2 A: a start with ADS1115 thresholds, not with the built-in ADC
  CHECK(!e.pump(0).running);
  feedCurrent(e, 3500, 2000, 3000);
  CHECK(e.pump(0).running);
  feedCurrent(e, 2000, 3000, 6000);  // above 1.5 A: keeps running
  CHECK(e.pump(0).running);
  feedCurrent(e, 1000, 6000, 7500);
  CHECK(!e.pump(0).running);
  e.setCurrentInternal(0, false);
  feedCurrent(e, 2000, 8000, 9000);
  CHECK(e.pump(0).running);
}

TEST(sensor_config_v1_blob_upgrades) {
  SensorConfig c;
  c.pumpLongMin = 33;
  uint8_t b[SensorConfig::kPackedSize];
  c.pack(b);
  b[0] = 1;  // what firmware 3.1.0 stored: the same first 136 bytes
  SensorConfig r;
  CHECK(r.unpack(b, SensorConfig::kPackedSizeV1));
  CHECK_EQ(r.pumpLongMin, 33);
  CHECK_EQ(r.pumpOnMaInt, 1000);  // missing in v1: today's default
  CHECK_EQ(r.pumpOffMaInt, 600);
  c.pumpOnMaInt = 4000;
  c.pack(b);
  CHECK(r.unpack(b, sizeof(b)) && r.pumpOnMaInt == 4000);
  c.pumpOffMaInt = 5000;
  CHECK(c.validate() != nullptr);
}

TEST(engine_current_without_sensor_signal_is_not_a_pump_run) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  for (uint64_t t = 0; t < 3000; t += 100) e.current(0, 40000, t);  // 0.04 V at the node: nothing connected
  CHECK(!e.pump(0).running);
  CHECK(!e.amps(0).valid);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)0);
  CHECK_EQ(c.count(EV_SENSOR_MISSING), (size_t)1);
  CHECK_EQ(c.last(EV_SENSOR_MISSING)->source, SRC_CURRENT);
  feedCurrent(e, 0, 3000, 4000);  // sensor connected: 1.25 V
  CHECK(e.amps(0).valid);           // readings at once, "connected" after 30 s
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)0);
  feedCurrent(e, 0, 4000, 34000);
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)1);
  feedCurrent(e, 8000, 34000, 36000);
  CHECK(e.pump(0).running);
  for (uint64_t t = 36000; t < 46000; t += 100) e.current(0, 2500000, t);  // wire to 3.3 V side: no signal
  CHECK(e.pump(0).running);  // 10 s without signal: the run is kept
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)0);
  for (uint64_t t = 46000; t < 67000; t += 100) e.current(0, 2500000, t);
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)1);
  CHECK(!e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)0);
}

// ---------- bilge water sensor (D69) ----------

struct FakeWater : WaterPins {
  uint32_t rw = kWaterOpen;  // water between the electrodes
  bool leakToGround = false;
  uint64_t us = 0;
  Drive a = Drive::Off, b = Drive::Off;
  struct Seg { Drive a, b; uint64_t from, to; };
  std::vector<Seg> segs;
  void drive(Drive na, Drive nb) override {
    if (!segs.empty()) segs.back().to = us;
    a = na;
    b = nb;
    segs.push_back({na, nb, us, us});
  }
  void delayUs(uint32_t d) override { us += d; }
  int32_t senseUv(uint8_t samples) override {
    us += (uint64_t)samples * 25;  // each ADC read takes time while the phase is applied
    if (leakToGround) return 30000;
    int32_t v1, v2;
    simWaterPhases(rw, v1, v2);
    if (a == Drive::High && b == Drive::Low) return v1;
    if (a == Drive::Low && b == Drive::High) return v2;
    return 0;
  }
};

TEST(water_phases_order_equal_and_floating_after) {
  FakeWater p;
  p.rw = 2000;
  WaterSample s = measureWater(p);
  CHECK_EQ(p.segs.size(), (size_t)3);
  CHECK(p.segs[0].a == Drive::High && p.segs[0].b == Drive::Low);
  CHECK(p.segs[1].a == Drive::Low && p.segs[1].b == Drive::High);
  CHECK(p.segs[2].a == Drive::Off && p.segs[2].b == Drive::Off);  // no current between cycles
  uint64_t d1 = p.segs[0].to - p.segs[0].from, d2 = p.segs[1].to - p.segs[1].from;
  CHECK_EQ(d1, d2);                       // equal charge both ways
  CHECK(d1 + d2 <= 3000);                 // active time within 3 ms
  CHECK(s.v1Uv > 0 && s.v2Uv > s.v1Uv);
}

TEST(water_resistance_and_vdd_check) {
  for (uint32_t rw : {0u, 300u, 1000u, 10000u, 50000u, 200000u}) {
    int32_t v1, v2;
    simWaterPhases(rw, v1, v2);
    WaterSample s{v1, v2};
    CHECK(waterSampleHealthy(s));  // V1 + V2 = Vdd for any Rw
    uint32_t r = waterResistance(s);
    CHECK(r + 2 >= rw && r <= rw + 2 + rw / 1000);
  }
  CHECK_EQ(waterResistance(WaterSample{3100000, 0}), kWaterOpen);  // open electrodes
  CHECK(waterSampleHealthy(WaterSample{3100000, 0}));               // ADC tops at 3.1 V: still within 15 %
  CHECK(!waterSampleHealthy(WaterSample{30000, 30000}));            // electrode touches ground
  CHECK(!waterSampleHealthy(WaterSample{3300000, 3300000}));        // short to supply
  CHECK(!waterSampleHealthy(WaterSample{2700000, 0}));              // 3.3 - 2.7 > 15 %
}

static WaterSample wsample(uint32_t rw) {
  WaterSample s;
  simWaterPhases(rw, s.v1Uv, s.v2Uv);
  return s;
}

static void feedWater(SensorEngine& e, uint32_t rw, uint64_t from, uint64_t to) {
  for (uint64_t t = from; t < to; t += 1000) e.water(wsample(rw), t);
}

TEST(water_on_off_with_delays_and_hysteresis) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  feedWater(e, kWaterOpen, 0, 5000);
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);  // reference at start: dry
  CHECK(c.ev[0].source == SRC_WATER && c.ev[0].valueI32() == 0 && (c.ev[0].flags & LF_REFERENCE));
  CHECK(e.waterView(5000).state == WaterState::Dry);
  feedWater(e, 1000, 5000, 14000);  // 9 s wet: not yet
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)0);
  feedWater(e, kWaterOpen, 14000, 15000);  // one dry cycle restarts the count
  feedWater(e, 1000, 15000, 25000);        // 10 cycles: 15..24 s
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)0);
  feedWater(e, 1000, 25000, 26000);
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)1);
  CHECK(e.waterView(26000).state == WaterState::Wet);
  feedWater(e, 60000, 26000, 100000);  // between 50 and 80 kOhm: stays wet (hysteresis)
  CHECK(e.waterView(100000).state == WaterState::Wet);
  feedWater(e, 100000, 100000, 129000);  // 29 s dry
  CHECK_EQ(c.count(EV_WATER_OFF), (size_t)0);
  feedWater(e, 100000, 129000, 131000);
  CHECK_EQ(c.count(EV_WATER_OFF), (size_t)1);
  CHECK_EQ(getU32(c.last(EV_WATER_OFF)->data), 85u);  // wet from 15 s to first dry cycle at 100 s
  ysum::DayRecord d = e.day().current();
  CHECK_EQ(d.waterCount, 1);
  CHECK_EQ(d.waterSec, 85u);
}

TEST(water_fault_events_and_no_state_change) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  FakeWater p;
  p.leakToGround = true;
  e.water(measureWater(p), 0);
  CHECK_EQ(c.count(EV_SENSOR_MISSING), (size_t)1);
  CHECK_EQ(c.last(EV_SENSOR_MISSING)->source, SRC_WATER);
  CHECK(e.waterView(0).fault);
  CHECK(e.waterView(0).state == WaterState::Unknown);
  p.leakToGround = false;
  p.rw = 500;
  e.water(measureWater(p), 1000);
  CHECK(e.waterView(1000).state == WaterState::Wet);  // first good cycle decides at once (reference)
  CHECK_EQ(e.day().current().waterCount, 1);
  for (uint64_t t = 2000; t <= 31000; t += 1000) e.water(measureWater(p), t);
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)1);  // after 30 s of healthy cycles
  p.leakToGround = true;
  for (uint64_t t = 32000; t < 62000; t += 1000) e.water(measureWater(p), t);
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)0);
  e.water(measureWater(p), 62000);
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)1);
  CHECK(e.waterView(62000).state == WaterState::Wet);  // the last state is kept through a fault
  CHECK_EQ(c.count(EV_WATER_OFF), (size_t)0);  // a fault is not "water gone"
  p.leakToGround = false;
  for (uint64_t t = 63000; t < 100000; t += 1000) e.water(measureWater(p), t);
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);  // no second reference after the fault
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)0);
}

// The reported bug: the water sensor turns faulty and healthy every few seconds. Nothing but one
// SENSOR_UNSTABLE per hour; the water state is written only when it really changes.
TEST(water_flapping_sensor_writes_no_storm) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  FakeWater p;
  for (uint64_t t = 0; t < 3600000ULL + 10000; t += 1000) {
    p.leakToGround = (t / 5000) % 2 == 1;  // 5 s healthy, 5 s faulty
    e.water(measureWater(p), t);
  }
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)0);
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)0);
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);  // the start reference only
  CHECK_EQ(c.count(EV_WATER_ON) + c.count(EV_WATER_OFF), (size_t)0);
  CHECK_EQ(c.count(EV_SENSOR_UNSTABLE), (size_t)1);
  CHECK_EQ(c.ev.size(), (size_t)2);
}

// Water / dry must hold at least 5 s, even with a shorter delay in the settings; only changes are written.
TEST(water_debounce_at_least_5_s) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig cfg;
  cfg.waterOnDelayS = 1;
  cfg.waterOffDelayS = 0;
  e.configure(cfg);
  feedWater(e, kWaterOpen, 0, 3000);
  for (int i = 0; i < 20; ++i) {  // 2 s wet, 2 s dry, ... : contact bounce
    feedWater(e, 1000, 3000 + i * 4000, 5000 + i * 4000);
    feedWater(e, kWaterOpen, 5000 + i * 4000, 7000 + i * 4000);
  }
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)0);
  feedWater(e, 1000, 83000, 87000);  // 4 s
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)0);
  feedWater(e, 1000, 87000, 89000);  // 5 s
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)1);
  feedWater(e, 1000, 89000, 200000);  // stays wet: nothing more
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)1);
  feedWater(e, kWaterOpen, 200000, 206000);
  CHECK_EQ(c.count(EV_WATER_OFF), (size_t)1);
}

TEST(water_disabled_and_config_v3) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig cfg;
  cfg.waterOn = 0;
  e.configure(cfg);
  feedWater(e, 500, 0, 20000);
  CHECK(c.ev.empty());
  SensorConfig v;
  v.waterWetOhm = 30000;
  v.waterOffDelayS = 60;
  uint8_t b[SensorConfig::kPackedSize];
  v.pack(b);
  SensorConfig r;
  CHECK(r.unpack(b, sizeof(b)));
  CHECK_EQ(r.waterWetOhm, 30000u);
  CHECK_EQ(r.waterOffDelayS, 60);
  b[0] = 2;  // a version 2 blob: water settings get defaults
  CHECK(r.unpack(b, SensorConfig::kPackedSizeV2));
  CHECK_EQ(r.waterWetOhm, 50000u);
  CHECK_EQ(r.waterOn, 1);
  v.waterDryOhm = 20000;  // below wet
  CHECK(v.validate() != nullptr);
}

TEST(summary_v1_files_still_read_and_v2_starts_new_file) {
  MemSegStore st(1 << 20);
  uint8_t old[32] = {};
  old[0] = 0x59; old[1] = 0x44; old[2] = 1;  // "YD" v1
  putU32(old + 4, 20000);
  putU16(old + 8, 7);
  putU16(old + 30, crc16(old, 30));
  st.files[0].assign(old, old + 32);
  ysum::SummaryLog log(st);
  CHECK(log.begin());
  ysum::DayRecord r;
  r.day = 20001;
  r.waterCount = 2;
  CHECK(log.append(r));
  CHECK_EQ(st.files.size(), (size_t)2);  // never mixes record sizes in one file
  std::vector<ysum::DayRecord> all;
  log.readAll(all);
  CHECK_EQ(all.size(), (size_t)2);
  CHECK_EQ(all[0].pumpCount[0], 7);
  CHECK_EQ(all[0].waterCount, 0);
  CHECK_EQ(all[1].waterCount, 2);
}

TEST(sim_water_appears_and_goes) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(true, false);
  SimSource sim;
  sim.start(SIM_NORMAL, 0);
  SimFrame f;
  for (uint64_t t = 0; t <= 480000; t += 1000) {
    sim.frame(t, f);
    e.water(WaterSample{f.waterV1Uv, f.waterV2Uv}, t);
  }
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)1);
  CHECK_EQ(c.count(EV_WATER_OFF), (size_t)1);
  CHECK_EQ(getU32(c.last(EV_WATER_OFF)->data), 120u);
}

// No repeated records (D77): a sensor record is written only when its state or value changed since the last
// record of that sensor; the reference record at start is the exception.
TEST(engine_no_repeated_records) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  // "Stopped responding" once; again only after a new "connected".
  for (uint64_t t = 0; t < 60000; t += 1000) e.presence(SRC_DEV_ADS_V, true, t);
  for (uint64_t t = 60000; t < 5 * 3600000ULL; t += 1000) e.presence(SRC_DEV_ADS_V, false, t);
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)1);
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)0);
  for (uint64_t t = 5 * 3600000ULL; t < 6 * 3600000ULL; t += 1000) e.presence(SRC_DEV_ADS_V, true, t);
  CHECK_EQ(c.count(EV_SENSOR_FOUND), (size_t)1);
  for (uint64_t t = 6 * 3600000ULL; t < 7 * 3600000ULL; t += 1000) e.presence(SRC_DEV_ADS_V, false, t);
  CHECK_EQ(c.count(EV_SENSOR_LOST), (size_t)2);
  // The order is always lost, found, lost ...
  int last = 0;
  for (auto& ev : c.ev) {
    if (ev.type != EV_SENSOR_LOST && ev.type != EV_SENSOR_FOUND) continue;
    CHECK(ev.type != last);
    last = ev.type;
  }
  // Same voltage, temperature and water state for an hour: the reference records only.
  Captured c2;
  SensorEngine f(Captured::sink, &c2);
  f.reset(false, true);
  for (uint64_t t = 0; t < 3600000; t += 1000) {
    f.voltage(0, uvForMv(12600 + (int32_t)(t / 1000 % 3) * 20), t);  // +-20 mV noise, step 100 mV
    f.temperature(0, 21000 + (int32_t)(t / 1000 % 2) * 100, t);      // +-0.1 C, step 0.5 C
    f.water(wsample(500), t);
  }
  CHECK_EQ(c2.count(EV_VALUE), (size_t)3);  // V1, T1, water: reference
  for (auto& ev : c2.ev) CHECK(ev.flags & LF_REFERENCE);
  CHECK_EQ(c2.count(EV_WATER_ON), (size_t)0);  // wet from the start: the reference says so
  // Humidity next to pump events only when it changed by 1 %RH since the last record.
  Captured c3;
  SensorEngine g(Captured::sink, &c3);
  g.reset(false, true);
  g.humidity(61000, 24000, 0);
  uint64_t t = 0;
  for (int run = 0; run < 3; ++run, t += 20000) {
    g.humidity(61000 + run * 300, 24000, t);  // within 1 %RH
    feedCurrent(g, 5000, t, t + 5000);
    feedCurrent(g, 0, t + 5000, t + 10000);
  }
  CHECK_EQ(c3.count(EV_PUMP_ON), (size_t)3);
  CHECK_EQ(c3.count(EV_PUMP_OFF), (size_t)3);
  CHECK_EQ(c3.count(EV_VALUE), (size_t)2);  // humidity + enclosure temperature references only
  g.humidity(62500, 24000, t);
  feedCurrent(g, 5000, t, t + 5000);
  CHECK_EQ(c3.count(EV_VALUE), (size_t)3);  // 1.5 %RH more: written once
  CHECK_EQ(c3.last(EV_VALUE)->valueI32(), 62500);
  feedCurrent(g, 0, t + 5000, t + 10000);
  CHECK_EQ(c3.count(EV_VALUE), (size_t)3);  // same humidity at PUMP_OFF: not again
}

// Temperature / humidity sensor not found at start: at most once a day, across restarts (D77).
TEST(engine_missing_temp_humidity_once_a_day) {
  MemKvStore kv;
  MissingDaily daily(kv);
  struct Ctx {
    MissingDaily* d;
    uint32_t utc;
  } cx{&daily, 1800000000};
  auto gate = [](void* p, uint32_t dev) {
    Ctx& x = *static_cast<Ctx*>(p);
    return x.d->allow(dev, x.utc);
  };
  auto boot = [&](Captured& c) {
    SensorEngine e(Captured::sink, &c);
    e.setMissingGate(gate, &cx);
    e.reset(false, true);
    e.presence(SRC_TEMP, false, 0);
    e.presence(SRC_DEV_SHT, false, 0);
    e.presence(SRC_DEV_ADS_V, false, 0);
    for (uint64_t t = 1000; t < 600000; t += 1000) e.presence(SRC_TEMP, false, t);  // probed again: silent
  };
  Captured c1;
  boot(c1);
  CHECK_EQ(c1.count(EV_SENSOR_MISSING), (size_t)3);
  cx.utc += 3600;  // restart an hour later
  Captured c2;
  boot(c2);
  CHECK_EQ(c2.count(EV_SENSOR_MISSING), (size_t)1);  // only the ADS1115
  CHECK_EQ(c2.last(EV_SENSOR_MISSING)->source, SRC_DEV_ADS_V);
  cx.utc += 24 * 3600 - 3600;  // 24 h after the first
  Captured c3;
  boot(c3);
  CHECK_EQ(c3.count(EV_SENSOR_MISSING), (size_t)3);
  // Time unknown: written once, then not until the time is known.
  MemKvStore kv2;
  MissingDaily d2(kv2);
  CHECK(d2.allow(SRC_TEMP + 2, 0));
  CHECK(!d2.allow(SRC_TEMP + 2, 0));
  CHECK(d2.allow(SRC_TEMP + 2, 1800000000));
  CHECK(!d2.allow(SRC_TEMP + 2, 1800000000 + 86399));
  CHECK(d2.allow(SRC_TEMP + 2, 1800000000 + 86400));
  CHECK(d2.allow(SRC_DEV_SHT, 1800000000));  // each sensor separately
  CHECK(d2.allow(SRC_TEMP + 2, 1700000000));  // clock moved back: allowed
  CHECK(dailyMissingDevice(SRC_TEMP + 7) && dailyMissingDevice(SRC_DEV_SHT));
  CHECK(!dailyMissingDevice(SRC_DEV_ADS_V) && !dailyMissingDevice(SRC_WATER) && !dailyMissingDevice(SRC_CURRENT));
}

// Voltage (D78): no alarm for a value out of limits since start (reference record only); below 1 V is
// "no voltage": NO_VOLTAGE / VOLTAGE_BACK once on each change during work, held 10 s, never at start.
// Recording rules without the normal range (D100 tests): Priority off for every channel, so no ALARM_* edges.
static void noPriority(SensorEngine& e) {
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.prio = 0;
  e.configure(v5, cc);
}

TEST(engine_voltage_no_voltage_state_without_priority) {
  auto feed = [](SensorEngine& e, int32_t mv, uint64_t from, uint64_t to) {
    for (uint64_t t = from; t < to; t += 1000) e.voltage(0, uvForMv(mv), t);
  };
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  noPriority(e);
  feed(e, 0, 0, 60000);  // nothing connected at start
  CHECK_EQ(c.ev.size(), (size_t)1);
  CHECK(c.ev[0].type == EV_VALUE && (c.ev[0].flags & LF_REFERENCE));
  CHECK(e.noVoltage(0));
  CHECK(!e.alarmActive(SRC_VOLT));
  feed(e, 12600, 60000, 80000);  // voltage appears: not a "return"
  CHECK_EQ(c.count(EV_VOLTAGE_BACK), (size_t)0);
  CHECK(!e.noVoltage(0));
  feed(e, 0, 80000, 89000);  // 9 s
  CHECK_EQ(c.count(EV_NO_VOLTAGE), (size_t)0);
  feed(e, 0, 89000, 3600000);  // 10 s and then an hour
  CHECK_EQ(c.count(EV_NO_VOLTAGE), (size_t)1);
  CHECK_EQ(c.last(EV_NO_VOLTAGE)->severity, SEV_ALARM);
  CHECK_EQ(c.count(EV_ALARM_RAISED), (size_t)0);  // no voltage is not a low-voltage alarm
  feed(e, 950, 3600000, 3700000);
  for (uint64_t t = 3700000; t < 3800000; t += 1000) e.voltage(0, uvForMv(t % 2000 ? 950 : 1050), t);
  CHECK_EQ(c.count(EV_VOLTAGE_BACK), (size_t)0);  // noise around 1 V: still no voltage
  feed(e, 12600, 3800000, 3809000);
  CHECK_EQ(c.count(EV_VOLTAGE_BACK), (size_t)0);
  feed(e, 12600, 3809000, 4000000);
  CHECK_EQ(c.count(EV_VOLTAGE_BACK), (size_t)1);
  CHECK_EQ(c.count(EV_NO_VOLTAGE), (size_t)1);
  CHECK_EQ(c.count(EV_ALARM_RAISED) + c.count(EV_ALARM_CLEARED), (size_t)0);

  // With Priority (D111): out of norm from the start is an edge with REFERENCE after 10 s (no D78 rule any more).
  for (int32_t startMv : {16000, 10000, 0}) {
    Captured c2;
    SensorEngine f(Captured::sink, &c2);
    f.reset(false, true);
    feed(f, startMv, 0, 9000);
    CHECK_EQ(c2.count(EV_ALARM_RAISED), (size_t)0);
    feed(f, startMv, 9000, 120000);
    CHECK_EQ(c2.count(EV_ALARM_RAISED), (size_t)1);
    const LogEventInput* r = c2.last(EV_ALARM_RAISED);
    CHECK(r && (r->flags & LF_REFERENCE) && (r->flags & LF_THRESHOLD));
    CHECK_EQ((r->flags & LF_HIGH) != 0, startMv == 16000);  // HIGH only above hi; not for low or no voltage
    CHECK(r->valueI32() >= startMv - 2 && r->valueI32() <= startMv + 2);  // ADC rounding
    CHECK(f.alarmActive(SRC_VOLT));
    CHECK_EQ(c2.count(EV_NO_VOLTAGE), (size_t)0);  // NO_VOLTAGE still never at start
  }
}

// ---------- D100: recording rules, last recorded values across restarts, log clear ----------

// What the app does at start: the log (all records so far, oldest first) fed newest first.
static void restoreFrom(SensorEngine& e, const std::vector<LogEventInput>& log) {
  for (auto it = log.rbegin(); it != log.rend(); ++it) e.restoreRecord(it->type, it->flags, it->source, it->valueI32());
}

TEST(sensor_config_defaults_and_migration_d100) {
  SensorConfig def;
  CHECK_EQ(def.stepMv, 200);
  CHECK_EQ(def.gapS, 60);
  CHECK_EQ(def.stepMc, 500);
  uint8_t b[SensorConfig::kPackedSize];
  SensorConfig old;
  old.stepMv = 100;  // what 3.5.6 and older stored by default
  old.gapS = 10;
  old.pack(b);
  CHECK_EQ(b[0], 5);
  const size_t v4 = SensorConfig::kPackedSizeV3;  // 3.5.7..3.5.10 stored the first 154 bytes as v4
  b[0] = 3;
  SensorConfig r;
  CHECK(r.unpack(b, v4));
  CHECK_EQ(r.stepMv, 200);  // old defaults become the new ones
  CHECK_EQ(r.gapS, 60);
  b[0] = 4;  // stored by 3.5.7: the owner's choice stays
  CHECK(r.unpack(b, v4));
  CHECK_EQ(r.stepMv, 100);
  CHECK_EQ(r.gapS, 10);
  old.stepMv = 150;  // changed by the owner before 3.5.7: stays
  old.pack(b);
  b[0] = 3;
  CHECK(r.unpack(b, v4));
  CHECK_EQ(r.stepMv, 150);
  CHECK_EQ(r.gapS, 10);
  CHECK(!r.unpack(b, sizeof(b)));  // v3 with the v5 size
  b[0] = 4;
  CHECK(!r.unpack(b, sizeof(b)));
  b[0] = 6;
  CHECK(!r.unpack(b, sizeof(b)));
}

// Noise just under the step and around the 1 V threshold writes nothing extra.
TEST(engine_voltage_noise_near_thresholds_d100) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  for (uint64_t t = 0; t < 3600000; t += 1000)  // 12.60 .. 12.79 V: under 0.2 V from the reference
    e.voltage(0, uvForMv(12600 + (int32_t)((t / 1000 * 37) % 190)), t);
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);
  // A real change: one record, at most one per 60 s however fast it moves.
  for (uint64_t t = 3600000; t < 3720000; t += 1000) e.voltage(0, uvForMv(13000 + (int32_t)(t - 3600000) / 100), t);
  CHECK(c.count(EV_VALUE) >= 2 && c.count(EV_VALUE) <= 3);
  // Around 1 V (0.90 .. 1.10 V) for an hour, then nothing at all for an hour.
  Captured c2;
  SensorEngine f(Captured::sink, &c2);
  f.reset(false, true);
  noPriority(f);
  for (uint64_t t = 0; t < 60000; t += 1000) f.voltage(0, uvForMv(12600), t);
  for (uint64_t t = 60000; t < 3660000; t += 1000) f.voltage(0, uvForMv(t % 3000 ? 900 : 1100), t);
  for (uint64_t t = 3660000; t < 7260000; t += 1000) f.voltage(0, uvForMv((int32_t)(t / 1000 % 7) * 90), t);
  CHECK_EQ(c2.count(EV_NO_VOLTAGE), (size_t)1);
  size_t values = c2.count(EV_VALUE);
  CHECK(values <= 3);  // reference, maybe the drop to ~1.1 V once
  for (auto& ev : c2.ev)
    if (ev.type == EV_VALUE) CHECK(ev.valueI32() >= kNoVoltageMv);  // no value records without voltage
  for (uint64_t t = 7260000; t < 7300000; t += 1000) f.voltage(0, uvForMv(12500), t);
  CHECK_EQ(c2.count(EV_VOLTAGE_BACK), (size_t)1);
  CHECK_EQ(c2.count(EV_VALUE), values);  // the return is the VOLTAGE_BACK record only
  CHECK_EQ(c2.count(EV_ALARM_RAISED), (size_t)0);
}

// Restarts without changes write nothing; a change beyond one step writes one reference (D100).
TEST(engine_restarts_without_changes_write_nothing_d100) {
  std::vector<LogEventInput> log;
  auto boot = [&](int32_t mv, int32_t mc, int32_t rh, int32_t enc, uint64_t ms) {
    Captured c;
    SensorEngine e(Captured::sink, &c);
    e.reset(false, true);
    restoreFrom(e, log);
    for (uint64_t t = 0; t < ms; t += 1000) {
      e.voltage(0, uvForMv(mv), t);
      e.temperature(0, mc, t);
      if (t % 10000 == 0) e.humidity(rh, enc, t);
    }
    log.insert(log.end(), c.ev.begin(), c.ev.end());
    return c.ev;
  };
  auto first = boot(12600, 21000, 55000, 24000, 30000);
  CHECK_EQ(first.size(), (size_t)4);  // V1, T1, humidity, enclosure: references (no record yet)
  for (auto& ev : first) CHECK(ev.flags & LF_REFERENCE);
  for (int i = 0; i < 10; ++i) {
    auto again = boot(12600 + (i % 3) * 60, 21000 + (i % 2) * 400, 55000 + (i % 2) * 900, 24000 + (i % 2) * 300, 30000);
    CHECK(again.empty());  // within one step of the last records: nothing
  }
  auto moved = boot(12900, 21600, 56500, 24000, 30000);  // V +0.3 V, T +0.6 C, RH +1.5 %
  CHECK_EQ(moved.size(), (size_t)3);
  for (auto& ev : moved) CHECK(ev.flags & LF_REFERENCE);
  CHECK(boot(12900, 21600, 56500, 24000, 30000).empty());
  // Simulation records do not count as the last real value.
  log.push_back(LogEventInput::make(EV_VALUE, SEV_INFO, SRC_VOLT).measurement(5000, MET_VOLTAGE, UNIT_V).flag(LF_SIM));
  CHECK(boot(12900, 21600, 56500, 24000, 30000).empty());
  // A channel without any record in the log: reference as before.
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  restoreFrom(e, log);
  e.temperature(3, 18000, 0);
  CHECK_EQ(c.count(EV_VALUE), (size_t)1);
  CHECK(c.ev[0].source == SRC_TEMP + 3 && (c.ev[0].flags & LF_REFERENCE));
}

// Starts without voltage (D100): one record when the state changes, none while it lasts, across restarts.
TEST(engine_start_without_voltage_d100) {
  std::vector<LogEventInput> log;
  auto boot = [&](int32_t mv, uint64_t from, uint64_t to) {
    Captured c;
    SensorEngine own(Captured::sink, &c);
    own.reset(false, true);
    noPriority(own);
  noPriority(own);
    restoreFrom(own, log);
    for (uint64_t t = from; t < to; t += 1000) own.voltage(0, uvForMv(mv), t);
    log.insert(log.end(), c.ev.begin(), c.ev.end());
    return c.ev;
  };
  auto b1 = boot(0, 0, 60000);  // never anything on this channel, nothing connected
  CHECK_EQ(b1.size(), (size_t)1);
  CHECK(b1[0].type == EV_VALUE && (b1[0].flags & LF_REFERENCE) && b1[0].valueI32() < kNoVoltageMv);
  for (int i = 0; i < 5; ++i) CHECK(boot(i * 150, 0, 60000).empty());  // still none: nothing
  // Voltage during work, then it goes: one NO_VOLTAGE.
  {
    Captured c;
    SensorEngine e(Captured::sink, &c);
    e.reset(false, true);
    noPriority(e);
  noPriority(e);
    restoreFrom(e, log);
    for (uint64_t t = 0; t < 30000; t += 1000) e.voltage(0, uvForMv(300), t);
    for (uint64_t t = 30000; t < 90000; t += 1000) e.voltage(0, uvForMv(12600), t);
    for (uint64_t t = 90000; t < 200000; t += 1000) e.voltage(0, uvForMv(200), t);
    CHECK_EQ(c.count(EV_VALUE), (size_t)1);  // voltage appeared (not a "return")
    CHECK_EQ(c.count(EV_NO_VOLTAGE), (size_t)1);
    CHECK_EQ(c.ev.size(), (size_t)2);
    log.insert(log.end(), c.ev.begin(), c.ev.end());
  }
  CHECK(boot(100, 0, 60000).empty());  // restart still without voltage: the log ends with NO_VOLTAGE
  auto back = boot(12600, 0, 60000);   // restart with voltage: a reference closes the no-voltage state
  CHECK_EQ(back.size(), (size_t)1);
  CHECK(back[0].type == EV_VALUE && (back[0].flags & LF_REFERENCE));
  // The log ends with NO_VOLTAGE and the voltage returns during work: VOLTAGE_BACK.
  log.push_back(LogEventInput::make(EV_NO_VOLTAGE, SEV_ALARM, SRC_VOLT).measurement(200, MET_VOLTAGE, UNIT_V));
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  noPriority(e);
  restoreFrom(e, log);
  for (uint64_t t = 0; t < 30000; t += 1000) e.voltage(0, uvForMv(150), t);
  for (uint64_t t = 30000; t < 60000; t += 1000) e.voltage(0, uvForMv(12600), t);
  CHECK_EQ(c.ev.size(), (size_t)1);
  CHECK_EQ(c.ev[0].type, EV_VOLTAGE_BACK);
  // A voltage value in the log and no voltage at start: one reference record of the state.
  std::vector<LogEventInput> l2 = {LogEventInput::make(EV_VALUE, SEV_INFO, SRC_VOLT).measurement(12600, MET_VOLTAGE, UNIT_V)};
  Captured c2;
  SensorEngine f(Captured::sink, &c2);
  f.reset(false, true);
  noPriority(f);
  restoreFrom(f, l2);
  for (uint64_t t = 0; t < 60000; t += 1000) f.voltage(0, uvForMv(0), t);
  CHECK_EQ(c2.ev.size(), (size_t)1);
  CHECK(c2.ev[0].type == EV_VALUE && (c2.ev[0].flags & LF_REFERENCE));
  CHECK_EQ(c2.count(EV_NO_VOLTAGE), (size_t)0);  // never at start (D78)
}

// After a log clear every channel is written again as a first value (reference), water included.
TEST(engine_forget_recorded_after_log_clear_d100) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  auto tick = [&](uint64_t from, uint64_t to) {
    for (uint64_t t = from; t < to; t += 1000) {
      e.voltage(0, uvForMv(12600), t);
      e.temperature(0, 21000, t);
      if (t % 10000 == 0) e.humidity(55000, 24000, t);
      e.water(wsample(500), t);
    }
  };
  tick(0, 60000);
  CHECK_EQ(c.count(EV_VALUE), (size_t)5);  // V1, T1, RH, enclosure, water
  tick(60000, 120000);
  CHECK_EQ(c.count(EV_VALUE), (size_t)5);
  c.ev.clear();
  e.forgetRecorded();
  tick(120000, 180000);
  CHECK_EQ(c.count(EV_VALUE), (size_t)5);
  for (auto& ev : c.ev) CHECK(ev.flags & LF_REFERENCE);
  CHECK_EQ(c.count(EV_WATER_ON), (size_t)0);
  CHECK_EQ(e.day().current().waterCount, 1);  // the daily summary does not count the water twice
  // Without voltage at the clear: the reference of the state, then nothing.
  Captured c2;
  SensorEngine f(Captured::sink, &c2);
  f.reset(false, true);
  noPriority(f);
  for (uint64_t t = 0; t < 30000; t += 1000) f.voltage(0, uvForMv(12600), t);
  for (uint64_t t = 30000; t < 60000; t += 1000) f.voltage(0, uvForMv(0), t);
  CHECK_EQ(c2.count(EV_NO_VOLTAGE), (size_t)1);
  c2.ev.clear();
  f.forgetRecorded();
  for (uint64_t t = 60000; t < 200000; t += 1000) f.voltage(0, uvForMv(0), t);
  CHECK_EQ(c2.ev.size(), (size_t)1);
  CHECK(c2.ev[0].type == EV_VALUE && (c2.ev[0].flags & LF_REFERENCE));
  for (uint64_t t = 200000; t < 230000; t += 1000) f.voltage(0, uvForMv(12600), t);
  CHECK_EQ(c2.ev.size(), (size_t)2);
  CHECK_EQ(c2.ev[1].type, EV_VALUE);  // the voltage came: a value (no NO_VOLTAGE in this log)
}

// D101: the second board showed "pump running" for 10 hours without a current sensor signal. The sensor was missing
// at start, a short saturated signal started a run, the signal went away; Lost only follows Present, so the run was
// never dropped (and blocked the network update: "pump running").
TEST(engine_no_pump_run_while_current_sensor_not_present_d101) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  for (uint64_t t = 0; t < 5000; t += 100) e.current(0, 40000, t);  // no signal at start: missing
  CHECK(e.presenceOf(SRC_CURRENT) == Presence::Missing);
  for (uint64_t t = 5000; t < 8000; t += 100) e.current(0, 1990000, t);  // 3 s of a saturated, valid-looking node
  for (uint64_t t = 8000; t < 36000000; t += 1000) e.current(0, 100000, t);  // 10 h without signal
  CHECK(!e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)0);
  CHECK_EQ(c.count(EV_PUMP_LONG_RUN), (size_t)0);
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)0);
  // Signal back but not yet "connected" (30 s): still no pump detection; then normal work.
  feedCurrent(e, 8000, 36000000, 36020000);
  CHECK(!e.pump(0).running);
  feedCurrent(e, 0, 36020000, 36050000);
  CHECK(e.presenceOf(SRC_CURRENT) == Presence::Present);
  feedCurrent(e, 8000, 36050000, 36053000);
  CHECK(e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)1);
  feedCurrent(e, 0, 36053000, 36057000);
  CHECK(!e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)1);
  // Lost during work, signal flickers back saturated: no run until the sensor is present again.
  for (uint64_t t = 36057000; t < 36100000; t += 100) e.current(0, 40000, t);
  CHECK(e.presenceOf(SRC_CURRENT) == Presence::Lost);
  for (uint64_t t = 36100000; t < 36105000; t += 100) e.current(0, 1990000, t);
  CHECK(!e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)1);
}

// ---------- D106: pump 1 current from the INA226 shunt ----------

TEST(sensor_config_v5_ina_current_d106) {
  SensorConfig def;
  CHECK_EQ(def.current1Src, kCurSrcHsts);  // as up to 3.5.10
  CHECK_EQ(def.shuntUohm, 10000u);
  CHECK_EQ(inaLimitMa(10000), 8192);  // 81.92 mV / 10 mOhm
  CHECK_EQ(inaLimitMa(100000), 819);
  CHECK_EQ(inaLimitMa(500), 163840);
  // A v4 blob of 3.5.10 keeps every setting and gets the clamp as pump 1 source.
  SensorConfig old;
  old.pumpOnMa = 2500;
  old.pumpOffMa = 1200;
  old.volt[0].gainPpm = 1010000;
  uint8_t b[SensorConfig::kPackedSize];
  old.pack(b);
  b[0] = 4;
  memset(b + SensorConfig::kPackedSizeV3, 0xEE, SensorConfig::kPackedSize - SensorConfig::kPackedSizeV3);
  SensorConfig r;
  CHECK(r.unpack(b, SensorConfig::kPackedSizeV3));
  CHECK_EQ(r.pumpOnMa, 2500);
  CHECK_EQ(r.volt[0].gainPpm, 1010000);
  CHECK_EQ(r.current1Src, kCurSrcHsts);
  CHECK_EQ(r.shuntUohm, 10000u);
  CHECK_EQ(r.inaGainPpm, 1000000);
  // v5 round trip.
  SensorConfig c;
  c.current1Src = kCurSrcIna;
  c.inaInvert = 1;
  c.shuntUohm = 750;
  c.inaZeroNv = -12500;
  c.inaGainPpm = 1030000;
  c.pack(b);
  CHECK(r.unpack(b, sizeof(b)));
  CHECK(r.inaCurrent());
  CHECK_EQ(r.inaInvert, 1);
  CHECK_EQ(r.shuntUohm, 750u);
  CHECK_EQ(r.inaZeroNv, -12500);
  CHECK_EQ(r.inaGainPpm, 1030000);
  // Validation.
  SensorConfig v;
  v.current1Src = 2;
  CHECK(v.validate() != nullptr);
  v = SensorConfig();
  v.shuntUohm = 99;
  CHECK(v.validate() != nullptr);
  v.shuntUohm = 1000001;
  CHECK(v.validate() != nullptr);
  v = SensorConfig();
  v.inaZeroNv = 500001;
  CHECK(v.validate() != nullptr);
  v = SensorConfig();
  v.inaGainPpm = 1200001;
  CHECK(v.validate() != nullptr);
  v = SensorConfig();
  v.current1Src = kCurSrcIna;
  CHECK(v.validate() == nullptr);
  v.applyNominal(48);
  CHECK(v.validate() != nullptr);  // the INA226 inputs end at 36 V
  v.current1Src = kCurSrcHsts;
  CHECK(v.validate() == nullptr);
  v = SensorConfig();
  v.current1Src = kCurSrcIna;
  v.shuntUohm = 100000;  // 100 mOhm: limit 0.819 A, default on threshold 1 A can never be reached
  CHECK(v.validate() != nullptr);
  v.pumpOnMa = 700;
  v.pumpOffMa = 400;
  CHECK(v.validate() == nullptr);
}

TEST(ina_shunt_maths_and_calibration_d106) {
  CHECK_EQ(shuntMa(5000000, 0, 10000, 1000000), 500);      // 5 mV / 10 mOhm
  CHECK_EQ(shuntMa(-5000000, 0, 10000, 1000000), -500);
  CHECK_EQ(shuntMa(5025000, 25000, 10000, 1000000), 500);  // zero offset removed
  CHECK_EQ(shuntMa(30000000, 0, 10000, 1100000), 3300);    // gain 1.1
  CHECK_EQ(shuntMa(81917500, 0, 500, 1000000), 163835);
  int32_t z = 0;
  int32_t quiet[4] = {5000, 7500, 2500, 5000};
  CHECK(shuntZeroFromSamples(quiet, 4, z) && z == 5000);
  int32_t running[4] = {30000000, 30000000, 30000000, 30000000};  // pump on: refused
  CHECK(!shuntZeroFromSamples(running, 4, z));
  CHECK_EQ(z, 5000);
  int32_t g = 0;
  CHECK(currentGainFromReference(3000, 3150, g) && g == 1050000);
  CHECK(!currentGainFromReference(3000, 3700, g));  // more than 20 % away
  CHECK(!currentGainFromReference(3000, 2300, g));
  CHECK(!currentGainFromReference(80, 84, g));      // pump off: nothing to calibrate
  CHECK_EQ(g, 1050000);
}

static SensorConfig inaConfig() {
  SensorConfig cfg;
  cfg.current1Src = kCurSrcIna;
  cfg.shuntUohm = 10000;  // 10 mOhm, limit 8.192 A
  return cfg;
}

static void feedShunt(SensorEngine& e, int32_t ma, uint64_t fromMs, uint64_t toMs, bool ok = true) {
  for (uint64_t t = fromMs; t < toMs; t += 100) e.shuntCurrent(0, ok, ma * 10000, false, t);  // mA x 10 mOhm = nV
}

TEST(engine_ina_current_pump_runs_d106) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.configure(inaConfig());
  feedShunt(e, 0, 0, 31000);
  CHECK(e.presenceOf(SRC_CURRENT) == Presence::Present);
  CHECK(e.amps(0).valid && e.amps(0).value == 0);
  feedShunt(e, 3000, 31000, 31500);  // 0.5 s: not a start
  feedShunt(e, 0, 31500, 32000);
  CHECK(!e.pump(0).running);
  feedShunt(e, 3000, 32000, 33500);  // the ADS1115 thresholds: on 1 A for 1 s
  CHECK(e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)1);
  CHECK_EQ(e.amps(0).value, 3000);
  feedShunt(e, 0, 33500, 36000);
  CHECK(!e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)1);
  // Reversed terminals: the same magnitude runs the pump; the signed value shows the direction.
  feedShunt(e, -3000, 36000, 38000);
  CHECK(e.pump(0).running);
  CHECK_EQ(e.amps(0).value, 3000);
  CHECK_EQ(e.signedMa(0), -3000);
  SensorConfig inv = inaConfig();
  inv.inaInvert = 1;
  e.configure(inv);
  feedShunt(e, -3000, 38000, 38100);
  CHECK_EQ(e.signedMa(0), 3000);
  CHECK_EQ(e.amps(0).value, 3000);
  CHECK_EQ(e.shuntRawMa(0), 3000);
  // Zero offset and gain from the settings.
  SensorConfig cal = inaConfig();
  cal.inaZeroNv = 100000;    // 0.1 mV = 10 mA
  cal.inaGainPpm = 1100000;
  e.configure(cal);
  e.shuntCurrent(0, true, 30100000, false, 40000);
  CHECK_EQ(e.amps(0).value, 3300);
  CHECK_EQ(e.shuntRawMa(0), 3000);
}

TEST(engine_ina_out_of_range_is_not_a_pump_start_d106) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.configure(inaConfig());
  feedShunt(e, 0, 0, 31000);
  for (uint64_t t = 31000; t < 41000; t += 100) e.shuntCurrent(0, true, 81917500, true, t);  // 10 s saturated
  CHECK(!e.pump(0).running);
  CHECK(!e.amps(0).valid);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)0);
  CHECK_EQ(c.count(EV_SENSOR_RANGE), (size_t)1);  // once
  CHECK_EQ(c.last(EV_SENSOR_RANGE)->valueI32(), 8192);
  feedShunt(e, 0, 41000, 42000);
  CHECK(e.amps(0).valid);
  // While running, an overload reading neither ends nor restarts the run.
  feedShunt(e, 3000, 42000, 44000);
  CHECK(e.pump(0).running);
  for (uint64_t t = 44000; t < 50000; t += 100) e.shuntCurrent(0, true, -kInaShuntFullNv, true, t);
  CHECK(e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)1);
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)0);
  feedShunt(e, 0, 50000, 53000);
  CHECK(!e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)1);
}

TEST(engine_ina_missing_is_no_signal_not_running_d106) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  e.configure(inaConfig());
  feedShunt(e, 0, 0, 5000, false);  // INA226 not found at start
  CHECK(e.presenceOf(SRC_CURRENT) == Presence::Missing);
  CHECK(!e.amps(0).valid);
  CHECK_EQ(c.count(EV_SENSOR_MISSING), (size_t)1);
  CHECK_EQ(c.last(EV_SENSOR_MISSING)->source, SRC_CURRENT);
  feedShunt(e, 3000, 5000, 20000);  // answers again: values at once, pump detection only once present (30 s)
  CHECK(e.amps(0).valid);
  CHECK(!e.pump(0).running);
  feedShunt(e, 0, 20000, 40000);
  CHECK(e.presenceOf(SRC_CURRENT) == Presence::Present);
  feedShunt(e, 3000, 40000, 42000);
  CHECK(e.pump(0).running);
  feedShunt(e, 3000, 42000, 80000, false);  // chip lost while running: run dropped after 30 s, no PUMP_OFF
  CHECK(e.presenceOf(SRC_CURRENT) == Presence::Lost);
  CHECK(!e.pump(0).running);
  CHECK(!e.amps(0).valid);
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)0);
}

// ---------- engine: channel slots (D108) ----------

TEST(engine_pump_on_ina2_slot_with_own_thresholds_d108) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig v5;  // pump 1 = clamp
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.extra = ChannelConfig::kIna2I;
  cc.ina2.shuntUohm = 2000;  // 2 mOhm: 1 A = 2 mV = 2,000,000 nV
  cc.pump[CUR_INA2] = {1, 2000, 1500};
  cc.prioFromPumps();  // 3.6.0: pump runs follow Priority (D111)
  e.configure(v5, cc);
  const uint8_t s = kCsInaFirst + 1;
  for (uint64_t t = 0; t < 31000; t += 100) e.shuntCurrent(s, true, 0, false, t);
  CHECK(e.presenceOf(SRC_CURRENT + s) == Presence::Present);
  for (uint64_t t = 31000; t < 33000; t += 100) e.shuntCurrent(s, true, 1800 * 2000, false, t);  // 1.8 A < 2 A
  CHECK(!e.pump(s).running);
  CHECK_EQ(e.amps(s).value, 1800);
  for (uint64_t t = 33000; t < 34500; t += 100) e.shuntCurrent(s, true, 2500 * 2000, false, t);
  CHECK(e.pump(s).running);
  const LogEventInput* on = c.last(EV_PUMP_ON);
  CHECK(on && on->source == SRC_CURRENT + s);  // 0x25
  for (uint64_t t = 34500; t < 37000; t += 100) e.shuntCurrent(s, true, 1000 * 2000, false, t);
  CHECK(!e.pump(s).running);
  const LogEventInput* off = c.last(EV_PUMP_OFF);
  CHECK(off && off->source == 0x25u);
  CHECK_EQ(e.day().current().pumpCount[0] + e.day().current().pumpCount[1], 0);  // the server counts this pump
  // Its own shunt settings: zero, gain, invert, saturation limit.
  cc.ina2.zeroNv = 200000;  // 0.2 mV = 100 mA at 2 mOhm
  cc.ina2.invert = 1;
  cc.prioFromPumps();  // 3.6.0: pump runs follow Priority (D111)
  e.configure(v5, cc);
  e.shuntCurrent(s, true, 1100 * 2000, false, 40000);
  CHECK_EQ(e.amps(s).value, 1000);
  CHECK_EQ(e.signedMa(s), -1000);
  CHECK_EQ(e.shuntCal(s).shuntUohm, 2000u);
  CHECK_EQ(e.shuntCal(0).shuntUohm, v5.shuntUohm);  // slot 0 = INA226 #1 settings (when it is I1)
}

TEST(engine_current_without_pump_flag_is_only_measured_d108) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.pump[CUR_CLAMP1].pump = 0;  // I1 (clamp 1) is a consumer, not a pump
  cc.prioFromPumps();  // 3.6.0: pump runs follow Priority (D111)
  e.configure(v5, cc);
  feedCurrent(e, 0, 0, 31000);
  feedCurrent(e, 5000, 31000, 40000);
  CHECK(!e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_ON), (size_t)0);
  CHECK(e.amps(0).valid && e.amps(0).value == 5000);
  cc.pump[CUR_CLAMP1].pump = 1;  // a pump again
  cc.prioFromPumps();  // 3.6.0: pump runs follow Priority (D111)
  e.configure(v5, cc);
  feedCurrent(e, 5000, 40000, 42000);
  CHECK(e.pump(0).running);
  cc.pump[CUR_CLAMP1].pump = 0;  // flag removed while running: the run is forgotten without PUMP_OFF
  cc.prioFromPumps();  // 3.6.0: pump runs follow Priority (D111)
  e.configure(v5, cc);
  CHECK(!e.pump(0).running);
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)0);
  // Clamp 1 in slot 2 (pump 1 = INA226 shunt) uses the clamp 1 zero.
  SensorConfig ina = v5;
  ina.current1Src = kCurSrcIna;
  ina.zeroUv[0] = 2450000;
  e.configure(ina, ChannelConfig::fromV5(ina));
  e.current(kCsClamp1, 2450000 / 2, 50000);  // node = zero / 2: 0 A with the clamp 1 zero
  CHECK(e.amps(kCsClamp1).valid && e.amps(kCsClamp1).value == 0);
  CHECK_EQ(e.lastAdcUv(kCsClamp1), 1225000);
}

TEST(engine_ina2_voltage_slot_d108) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  const uint8_t s = kVsInaFirst + 1;  // ina2.v: 0x16
  cc.volt[s - kVoltChannels].gainPpm = 1010000;
  cc.volt[s - kVoltChannels].lowMv = 11500;
  e.configure(v5, cc);
  e.voltageBus(s, 12000000, 0);
  CHECK(e.volt(s).valid);
  CHECK_EQ(e.volt(s).value, 12120);  // own gain
  const LogEventInput* ref = c.last(EV_VALUE);
  CHECK(ref && ref->source == 0x16u && (ref->flags & LF_REFERENCE));
  for (uint64_t t = 1000; t <= 12000; t += 1000) e.voltageBus(s, 11200000, t);  // 11.31 V < own 11.5 V
  CHECK(e.alarmActive(0x16));
  CHECK(!e.alarmActive(SRC_VOLT));
  // Last recorded value restored from the log for the new slot as for V1..V4.
  Captured c2;
  SensorEngine f(Captured::sink, &c2);
  f.reset(false, true);
  f.configure(v5, cc);
  f.restoreRecord(EV_VALUE, 0, 0x16, 12120);
  f.voltageBus(s, 12000000, 0);
  CHECK_EQ(c2.count(EV_VALUE), (size_t)0);  // unchanged: no new reference
  // INA226 #2 optional: missing at start is info, gated once a day; lost drops the voltage value.
  CHECK(dailyMissingDevice(SRC_DEV_INA2));
  e.presence(SRC_DEV_INA2, true, 0);
  e.presence(SRC_DEV_INA2, false, 13000);
  e.presence(SRC_DEV_INA2, false, 44000);
  CHECK(e.presenceOf(SRC_DEV_INA2) == Presence::Lost);
  CHECK(!e.volt(s).valid);
  CHECK_EQ(c.last(EV_SENSOR_LOST)->severity, SEV_INFO);
}

// ---------- 3.5.13: block ch2, main pump (D109) ----------

TEST(channel_config2_from_3_5_12_and_roundtrip_d109) {
  SensorConfig v5;
  v5.current1Src = kCurSrcIna;
  v5.pumpOnMs = 1500;
  v5.pumpOffMs = 3000;
  v5.tempLowC10 = -50;
  v5.tempHighC10 = 450;
  // 3.5.12 block (v1) as stored, then no ch2: the 3.5.13 fields come from v5.
  ChannelConfig c12 = ChannelConfig::fromV5(v5);
  c12.extra = ChannelConfig::kIna2I;
  c12.ina2.shuntUohm = 500;
  c12.pump[CUR_INA2].pump = 1;
  c12.pump[CUR_INA2].onMa = 4000;
  uint8_t b1[ChannelConfig::kPackedSize];
  c12.pack(b1);
  ChannelConfig c;
  CHECK(c.unpack(b1, sizeof(b1)));
  c.init2FromV5(v5);
  CHECK_EQ(c.main, (uint8_t)CUR_INA1);
  CHECK_EQ(c.v5Src, kCurSrcIna);
  CHECK_EQ(c.pump[CUR_INA2].onMs, 1500);
  CHECK_EQ(c.pump[CUR_CLAMP2].offMs, 3000);
  CHECK_EQ(c.tempLow(3, v5), -50);
  CHECK_EQ(c.ina2.shuntUohm, 500u);  // 3.5.12 fields kept
  CHECK(!c.fixMain());               // INA226 #1 is flagged (fromV5): stays main
  CHECK(c.validate(v5) == nullptr);
  // New settings, round trip of both blocks; ch2 after v1 keeps the v1 fields.
  c.main = CUR_INA2;
  c.ina1V = 0;
  c.clampGainPpm[1] = 1012345;
  c.tempOwn = 0x05;
  c.tLowC10[2] = 100;
  c.tHighC10[2] = 300;
  c.shtAlarm = ChannelConfig::kShtRh;
  c.rhLow = 30;
  c.rhHigh = 70;
  c.pump[CUR_INA2].onMs = 500;
  c.pump[CUR_INA2].offMs = 9000;
  CHECK(c.validate(v5) == nullptr);
  uint8_t b2[ChannelConfig::kPacked2Size];
  c.pack(b1);
  c.pack2(b2);
  ChannelConfig r;
  CHECK(r.unpack(b1, sizeof(b1)));
  CHECK(r.unpack2(b2, sizeof(b2)));
  CHECK_EQ(r.main, (uint8_t)CUR_INA2);
  CHECK_EQ(r.ina1V, 0);
  CHECK_EQ(r.clampGainPpm[1], 1012345);
  CHECK_EQ(r.tempLow(2, v5), 100);
  CHECK_EQ(r.tempHigh(2, v5), 300);
  CHECK_EQ(r.tempLow(1, v5), -50);   // common
  CHECK_EQ(r.rhHigh, 70);
  CHECK_EQ(r.pump[CUR_INA2].offMs, 9000);
  CHECK_EQ(r.pump[CUR_INA2].onMa, 4000);
  CHECK_EQ(r.ina2.shuntUohm, 500u);
  // Bad blocks are refused and change nothing.
  b2[0] = 9;
  CHECK(!r.unpack2(b2, sizeof(b2)));
  b2[0] = ChannelConfig::kVersion2;
  b2[1] = CUR_CLAMP2;  // clamp 2 cannot be the main pump
  CHECK(!r.unpack2(b2, sizeof(b2)));
  CHECK(!r.unpack2(b2, sizeof(b2) - 1));
  CHECK_EQ(r.main, (uint8_t)CUR_INA2);
}

TEST(channel_config2_main_pump_mirror_and_rollback_d109) {
  SensorConfig v5;
  ChannelConfig c = ChannelConfig::fromV5(v5);
  // Main pump on INA226 #2: v5 says "HSTS016L" (3.5.11 / 3.5.12 after a rollback use clamp 1), mainInaN set.
  c.main = CUR_INA2;
  c.extra = 0;
  c.pump[CUR_INA2] = {1, 2000, 800, 700, 2500};
  c.mirrorToV5(v5);
  CHECK_EQ(v5.current1Src, kCurSrcHsts);
  CHECK_EQ(v5.mainInaN, 2);
  CHECK_EQ(v5.pumpOnMa, 2000);
  CHECK_EQ(v5.pumpOffMs, 2500);
  CHECK(v5.validate() == nullptr);
  CHECK_EQ(mainCur(v5), CUR_INA2);
  // Slots: main in slot 0 (journal 0x21), clamp 1 in its own slot, INA226 #1 in its own, clamp 2 in slot 1.
  CHECK_EQ(curOfSlot(0, v5), CUR_INA2);
  CHECK_EQ(curOfSlot(1, v5), CUR_CLAMP2);
  CHECK_EQ(curOfSlot(kCsClamp1, v5), CUR_CLAMP1);
  CHECK_EQ(curOfSlot(kCsInaFirst, v5), CUR_INA1);
  CHECK_EQ(curOfSlot(kCsInaFirst + 1, v5), kCurIds);
  CHECK_EQ(slotOfCur(CUR_INA2, v5), 0);
  CHECK_EQ(slotOfCur(CUR_CLAMP1, v5), kCsClamp1);
  CHECK(c.inaCurrentOn(2, v5) && !c.inaCurrentOn(1, v5) && !c.clamp1On(v5));
  CHECK_EQ(chanSrc(CH_INA2_I, v5, true), 0x21u);
  CHECK_EQ(chanSrc(CH_CLAMP1_I, v5, true), 0x23u);
  c.v5OnMa = v5.pumpOnMa; c.v5OffMa = v5.pumpOffMa; c.v5OnMs = v5.pumpOnMs; c.v5OffMs = v5.pumpOffMs; c.v5Src = v5.current1Src;
  CHECK(!c.syncFromV5(v5));
  // Rolled back to 3.5.12, pump 1 switched there to the INA226 #1 shunt, delays changed: back on 3.5.13 it is
  // the main pump and takes the delays; INA226 #2 keeps its own settings.
  v5.current1Src = kCurSrcIna;
  v5.mainInaN = 0;  // not stored in v5
  v5.pumpOnMs = 3000;
  CHECK(c.syncFromV5(v5));
  CHECK_EQ(c.main, (uint8_t)CUR_INA1);
  CHECK_EQ(c.pump[CUR_INA1].onMs, 3000);
  CHECK_EQ(c.pump[CUR_INA2].onMs, 700);
  CHECK_EQ(c.pump[CUR_INA2].onMa, 2000);
  // fixMain: the main pump loses its flag -> the first flagged candidate; none flagged -> stays.
  c.pump[CUR_INA1].pump = 0;
  c.pump[CUR_INA2].pump = 0;
  c.pump[CUR_CLAMP1].pump = 1;
  CHECK(c.fixMain());
  CHECK_EQ(c.main, (uint8_t)CUR_CLAMP1);
  c.pump[CUR_INA2].pump = 1;
  CHECK(!c.fixMain());  // clamp 1 is still flagged: the owner's choice stays
  c.pump[CUR_CLAMP1].pump = 0;
  CHECK(c.fixMain());
  CHECK_EQ(c.main, (uint8_t)CUR_INA2);
  c.pump[CUR_INA2].pump = 0;
  CHECK(!c.fixMain());
  CHECK_EQ(c.main, (uint8_t)CUR_INA2);
  // 48 V: no INA226 main pump.
  c.main = CUR_INA2;
  SensorConfig v48 = v5;
  v48.applyNominal(48);
  v48.current1Src = kCurSrcHsts;
  CHECK(c.validate(v48) != nullptr);
  c.main = CUR_CLAMP1;
  c.applyNominal(48);
  CHECK(c.validate(v48) == nullptr);
  // Bad 3.5.13 values.
  c.pump[CUR_CLAMP1].onMs = 50;
  CHECK(c.validate(v5) != nullptr);
  c.pump[CUR_CLAMP1].onMs = 1000;
  c.clampGainPpm[0] = 700000;
  CHECK(c.validate(v5) != nullptr);
  c.clampGainPpm[0] = 1000000;
  c.tempOwn = 1;
  c.tLowC10[0] = 500;
  c.tHighC10[0] = 400;
  CHECK(c.validate(v5) != nullptr);
}

TEST(engine_pump_delays_per_channel_and_clamp_gain_d109) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig v5;  // main pump = clamp 1 (slot 0)
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.pump[CUR_CLAMP1].onMs = 300;
  cc.pump[CUR_CLAMP1].offMs = 5000;
  e.configure(v5, cc);
  feedCurrent(e, 0, 0, 31000);
  feedCurrent(e, 3000, 31000, 31400);  // 0.4 s above: on after 0.3 s (v5 says 1 s)
  CHECK(e.pump(0).running);
  feedCurrent(e, 0, 31400, 34400);  // 3 s below: still on (off after 5 s)
  CHECK(e.pump(0).running);
  feedCurrent(e, 0, 34400, 37000);
  CHECK(!e.pump(0).running);
  // Clamp gain: the reading scales, the raw value (for the calibration) does not.
  cc.clampGainPpm[0] = 1100000;
  e.configure(v5, cc);
  feedCurrent(e, 2000, 37000, 37200);
  CHECK(e.amps(0).value >= 2195 && e.amps(0).value <= 2205);
  CHECK(e.clampRawMa(0) >= 1995 && e.clampRawMa(0) <= 2005);
  int32_t g = 0;
  CHECK(currentGainFromReference(e.clampRawMa(0), 2100, g));
  CHECK(g >= 1048000 && g <= 1052000);
}

TEST(engine_own_temperature_limits_and_humidity_alarms_d109) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig v5;  // common limits -10..60 C
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.tempOwn = 0x02;  // T2: own 0..30 C
  cc.tLowC10[1] = 0;
  cc.tHighC10[1] = 300;
  e.configure(v5, cc);
  for (uint64_t t = 0; t < 12000; t += 1000) {
    e.temperature(0, 40000, t);  // T1 at 40 C: within the common limits
    e.temperature(1, 40000, t);  // T2 at 40 C: above its own 30 C
  }
  CHECK_EQ(c.count(EV_ALARM_RAISED), (size_t)1);
  CHECK_EQ(c.last(EV_ALARM_RAISED)->source, SRC_TEMP + 1);
  // Humidity: no alarm while off (as before), then with limits on.
  for (uint64_t t = 12000; t < 24000; t += 1000) e.humidity(90000, 25000, t);
  CHECK_EQ(c.count(EV_ALARM_RAISED), (size_t)1);
  cc.prio |= chBit(CH_SHT_T) | chBit(CH_SHT_H);  // 3.6.0: Priority (ch2.shtAlarm is its mirror)
  cc.rhHigh = 80;
  cc.shtHighC10 = 200;  // 20 C
  e.configure(v5, cc);
  for (uint64_t t = 24000; t < 36000; t += 1000) e.humidity(90000, 25000, t);
  CHECK_EQ(c.count(EV_ALARM_RAISED), (size_t)3);
  bool rh = false, st = false;
  for (auto& ev : c.ev)
    if (ev.type == EV_ALARM_RAISED) {
      rh |= ev.source == SRC_HUMIDITY;
      st |= ev.source == SRC_SHT_TEMP;
    }
  CHECK(rh && st);
  for (uint64_t t = 36000; t < 48000; t += 1000) e.humidity(70000, 15000, t);
  CHECK_EQ(c.count(EV_ALARM_CLEARED), (size_t)2);
}

TEST(engine_main_pump_on_ina2_d109) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.main = CUR_INA2;
  cc.ina2.shuntUohm = 2000;
  cc.pump[CUR_INA2] = {1, 2000, 1500, 500, 1000};
  cc.mirrorToV5(v5);
  cc.prioFromPumps();  // 3.6.0: pump runs follow Priority (D111)
  e.configure(v5, cc);
  for (uint64_t t = 0; t < 31000; t += 100) e.shuntCurrent(0, true, 0, false, t);
  for (uint64_t t = 31000; t < 31700; t += 100) e.shuntCurrent(0, true, 2500 * 2000, false, t);
  CHECK(e.pump(0).running);
  CHECK(c.last(EV_PUMP_ON) && c.last(EV_PUMP_ON)->source == SRC_CURRENT);  // 0x21: the main pump
  CHECK_EQ(e.shuntCal(0).shuntUohm, 2000u);
  // ADS1115 #2 lost: the INA226 #2 main pump keeps running.
  e.presence(SRC_DEV_ADS_I, true, 31700);
  e.presence(SRC_DEV_ADS_I, false, 31800);
  e.presence(SRC_DEV_ADS_I, false, 70000);
  CHECK(e.pump(0).running);
  for (uint64_t t = 70000; t < 71500; t += 100) e.shuntCurrent(0, true, 0, false, t);
  CHECK(!e.pump(0).running);
  CHECK_EQ(e.day().current().pumpCount[0], 1);  // the simple summary counts the main pump
}

TEST(channel_config2_main_pump_prefers_a_channel_switched_on_d109) {
  SensorConfig v5;
  ChannelConfig c = ChannelConfig::fromV5(v5);  // ina1.i, clamp1.i, clamp2.i marked "pump" (as in 3.5.11)
  c.main = CUR_INA1;
  c.extra = ChannelConfig::kIna2I;  // INA226 #2 current switched on; clamp 1 is not (no clamp fitted)
  c.pump[CUR_INA2].pump = 1;
  c.pump[CUR_INA1].pump = 0;  // the owner unmarks the main pump
  CHECK(c.fixMain());
  CHECK_EQ(c.main, (uint8_t)CUR_INA2);  // not clamp 1, which is marked but not read
  // Nothing marked is switched on: the first marked one.
  c.extra = 0;
  c.pump[CUR_INA2].pump = 0;
  CHECK(c.fixMain());
  CHECK_EQ(c.main, (uint8_t)CUR_CLAMP1);
}

TEST(engine_pump_runs_today_by_slot_for_the_status_screen_d109) {
  Captured c;
  SensorEngine e(Captured::sink, &c);
  e.reset(false, true);
  SensorConfig v5;
  ChannelConfig cc = ChannelConfig::fromV5(v5);
  cc.extra = ChannelConfig::kIna2I;
  cc.ina2.shuntUohm = 2000;
  cc.pump[CUR_INA2] = {1, 2000, 1500};
  cc.prioFromPumps();  // 3.6.0: pump runs follow Priority (D111)
  e.configure(v5, cc);
  const uint8_t s = kCsInaFirst + 1;
  for (uint64_t t = 0; t < 31000; t += 100) e.shuntCurrent(s, true, 0, false, t);
  for (int run = 0; run < 2; ++run) {
    uint64_t t0 = 31000 + run * 20000;
    for (uint64_t t = t0; t < t0 + 6000; t += 100) e.shuntCurrent(s, true, 2500 * 2000, false, t);
    for (uint64_t t = t0 + 6000; t < t0 + 10000; t += 100) e.shuntCurrent(s, true, 0, false, t);
  }
  CHECK_EQ(c.count(EV_PUMP_OFF), (size_t)2);
  CHECK_EQ(e.runsToday(s), 2);
  CHECK(e.secToday(s) >= 10 && e.secToday(s) <= 14);
  CHECK_EQ(e.runsToday(0), 0);
  CHECK_EQ(e.day().current().pumpCount[0] + e.day().current().pumpCount[1], 0);  // the day summary is unchanged
}

TEST(channel_state_no_signal_before_out_of_range_d109) {
  // on, devFound, noSignal, rangeOut, valid, alarm, noVolt
  CHECK(std::string(channelState(true, true, true, true, false, false, false)) == "no signal");  // stale range flag
  CHECK(std::string(channelState(true, false, true, true, false, false, false)) == "not found");
  CHECK(std::string(channelState(true, true, false, true, false, false, false)) == "beyond sensor range");
  CHECK(std::string(channelState(false, true, true, true, true, true, true)) == "off");
  CHECK(std::string(channelState(true, false, false, true, true, false, false)) == "not found");
  CHECK(std::string(channelState(true, true, false, false, false, false, false)) == "waiting");
  CHECK(std::string(channelState(true, true, false, false, true, true, true)) == "alarm");
  CHECK(std::string(channelState(true, true, false, false, true, false, true)) == "no voltage");
  CHECK(std::string(channelState(true, true, false, false, true, false, false)) == "found");
}
