#include "sensors.h"

#include <esp_timer.h>
#include <freertos/semphr.h>

#include <atomic>
#include <vector>

#include "../app_config.h"
#include "../board_pins.h"
#include "../core/ads1115.h"
#include "../core/channel_store.h"
#include "../core/ina226.h"
#include "../core/onewire.h"
#include "../core/sht.h"
#include "../core/temp_slots.h"
#include "../platform/gpio_onewire.h"
#include "../platform/internal_adc.h"
#include "../platform/water_pins.h"
#include "../platform/wire_i2c.h"
#include "log_task.h"
#include "rtos.h"
#include "storage.h"
#include "time_svc.h"

#if YM_PROTOTYPE
#include "../core/sim_source.h"
#endif

using namespace ylog;
using namespace ysens;
using ysettings::Key;

namespace sensors {
namespace {

struct Cmd {
  CmdType type;
  uint8_t a;
  int32_t v;
  uint32_t id;
  SensorConfig cfg;
  ChannelConfig cc;
};

QueueHandle_t queue = nullptr;
SemaphoreHandle_t mtx = nullptr;
Snapshot snap = {};
std::atomic<uint32_t> nextId{1};
uint32_t replyId = 0;
char replyText[120] = "";

// ---- t_sens only ----
WireI2c bus;
Ads1115 adsV(bus, kAdsVoltAddr), adsI(bus, kAdsCurrentAddr);
Sht sht(bus);
Ina226 inas[kInaCount] = {Ina226(bus, kInaAddr), Ina226(bus, kIna2Addr), Ina226(bus, kIna3Addr),
                          Ina226(bus, kIna4Addr)};  // INA226 #1..#4 (D108, D111)
Ina226& ina = inas[0];
const char* const kInaName[kInaCount] = {"INA226 #1", "INA226 #2", "INA226 #3", "INA226 #4"};
const uint32_t kInaDev[kInaCount] = {SRC_DEV_INA, SRC_DEV_INA2, SRC_DEV_INA3, SRC_DEV_INA4};
bool inaFound(uint8_t n);
bool internalAdcOk = false;
GpioWaterPins waterPins(pins::kWaterDriveA, pins::kWaterDriveB, pins::kWaterSense);
bool waterFitted = false;
#if YM_PROTOTYPE
bool waterMon = true;  // '[water] ...' line every cycle (serial 'watermon off')
bool curMon = true;  // print node voltage and current of channel 1 every second (serial 'curmon off')
#else
constexpr bool waterMon = false, curMon = false;  // release: no per-cycle serial lines (D86)
#endif
CurrentSource curSrc[kCurrentSlots] = {};
VoltSource voltSrc[kVoltSlots] = {};
int32_t nodeUv[kCurrentSlots] = {};
int32_t shuntNv[kCurrentSlots] = {};
bool v1Ina = false;              // V1 read by INA226 #1 in the last voltage cycle
bool seen[kChanCount] = {};      // channel answered at least once since start (D108)
GpioOneWire owBits(pins::kOneWire);
OneWire ow(owBits);
Ds18b20Bus dsBus(ow);
RomSlots romSlots;               // T<n> -> ROM, kept in NVS (D108)
uint8_t roms[kMaxTemps][8];      // by slot: T1..T8
bool romFitted[kMaxTemps] = {};  // slot found on the bus in this run
uint8_t romCount = 0;            // slots found
bool convPending = false;
uint64_t convAtMs = 0;

void sink(void*, const LogEventInput& ev) { log_task::post(ev); }
bool missingGate(void*, uint32_t dev) {
  static MissingDaily daily(storage::mainKv());
  return daily.allow(dev, time_svc::nowUtc());
}
SensorEngine engine(sink, nullptr);
SensorConfig conf;
ChannelConfig chConf;            // D108: ym-sens/ch
ChannelNames names;              // ym-sens/names; read and written under namesMtx (web, cloud, t_sens)
ChannelLabels labels;            // names (32 bytes) and words, D111; under namesMtx
SemaphoreHandle_t namesMtx = nullptr;
#if YM_PROTOTYPE
SimSource sim;
bool simOn = false;
SensorConfig savedConf;  // real settings while the simulation runs
ChannelConfig savedChConf;
#else
constexpr bool simOn = false;  // the simulation exists in prototype builds only
#endif
int32_t lastVoltUv[kVoltSlots] = {};
bool voltSeen[kVoltSlots] = {};

// Zero calibration in progress.
bool zeroActive = false;
uint32_t zeroCmdId = 0;
int8_t zeroSlot = -1;  // -1: all current channels being read; else only this slot (one card, D109)
uint8_t zeroCount = 0;
int32_t zeroBuf[kCurrentSlots][cfg::kZeroSamples];

uint64_t nowMs() { return (uint64_t)(esp_timer_get_time() / 1000); }

void reply(uint32_t id, const char* fmt, ...) {
  char buf[sizeof(replyText)];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.printf("[sensors] %s\n", buf);
  xSemaphoreTake(mtx, portMAX_DELAY);
  strlcpy(replyText, buf, sizeof(replyText));
  replyId = id;
  xSemaphoreGive(mtx);
}

void sensorPower(bool on) {
  if (pins::kSensorPower >= 0) digitalWrite(pins::kSensorPower, on ? HIGH : LOW);
}

// Channel blocks ch, ch2, ch3, nm2, words, the old names and the v5 block (core/channel_store). In simulation the
// store writes nothing (D62).
ChannelStore& store() {
  static ChannelStore s(storage::settings());
  return s;
}

// Both settings blocks (D108): pump 1 thresholds mirrored into the v5 block, both validated, the channel block
// written first, then the v5 block; then applied. In simulation nothing is saved: changes and calibrations last
// until the simulation ends (D62). nullptr = done, else the reason (English).
const char* storeConfig(SensorConfig c5, ChannelConfig cc) {
  cc.pumpsFromPrio();  // the old pump flags mirror Priority (3.5.x after a rollback, D111)
  cc.fixMain();        // the main pump: the first current channel with Priority (D109, D111)
  cc.mirrorToV5(c5);
  cc.v5OnMa = c5.pumpOnMa;
  cc.v5OffMa = c5.pumpOffMa;
  cc.v5OnMs = c5.pumpOnMs;
  cc.v5OffMs = c5.pumpOffMs;
  cc.v5Src = c5.current1Src;
  if (const char* why = c5.validate()) return why;
  if (const char* why = cc.validate(c5)) return why;
  if (!store().saveChannels(cc) || !store().saveSensor(c5)) return "settings not saved";  // simulation: nothing written
  bool newSource = mainCur(c5) != mainCur(conf);
  conf = c5;
  chConf = cc;
  engine.configure(conf, chConf);
  if (newSource) {  // a run seen by the other sensor says nothing about this one
    engine.clearPump(0);
    engine.clearPump(kCsClamp1);
    engine.clearPump(kCsInaFirst);
    engine.clearPump(kCsInaFirst + 1);
  }
  return nullptr;
}

void saveDay(bool clean) {
  uint8_t b[ysum::DayAccumulator::kStateSize];
  engine.day().save(b, clean);
  storage::settings().setBlob(Key::SumToday, b, sizeof(b));
}

// ---- hardware ----

void saveRomSlots() {
  uint8_t b[RomSlots::kPackedSize];
  romSlots.pack(b);
  if (!storage::settings().setBlob(Key::TempRoms, b, sizeof(b))) Serial.println("[sensors] DS18B20 numbers not saved");
}

// Each found sensor keeps the number it had before (D108); new sensors take free numbers.
void searchTemps() {
  uint8_t found[kMaxTemps][8];
  uint8_t slotOf[kMaxTemps];
  size_t n = ow.search(found, kMaxTemps);
  if (romSlots.assign(found, n, slotOf)) saveRomSlots();
  for (size_t i = 0; i < n; ++i) {
    uint8_t s = slotOf[i];
    if (s == kNoSlot || romFitted[s]) continue;
    memcpy(roms[s], found[i], 8);
    romFitted[s] = true;
    ++romCount;
  }
}

// Serial / page: forget the stored numbers and number the sensors found now in ROM order (T1 = lowest ROM).
uint8_t renumberTemps() {
  romSlots.clear();
  for (bool& f : romFitted) f = false;
  romCount = 0;
  convPending = false;
  engine.resetTemps();
  searchTemps();
  saveRomSlots();
  for (uint8_t i = 0; i < kMaxTemps; ++i)
    if (romFitted[i]) engine.presence(SRC_TEMP + i, true, nowMs());
  return romCount;
}

bool inaFound(uint8_t n) { return engine.presenceOf(kInaDev[n - 1]) == Presence::Present; }

void probeAll(bool first) {
  engine.presence(SRC_DEV_ADS_V, adsV.probe(), nowMs());
  engine.presence(SRC_DEV_ADS_I, adsI.probe(), nowMs());
  for (uint8_t n = 1; n <= kInaCount; ++n)
    if (!inaFound(n)) engine.presence(kInaDev[n - 1], inas[n - 1].begin(), nowMs());
  if (sht.kind() == ShtKind::None) sht.detect();
  engine.presence(SRC_DEV_SHT, sht.kind() != ShtKind::None, nowMs());
  if (romCount == 0) {
    searchTemps();
    for (uint8_t i = 0; i < kMaxTemps; ++i)
      if (romFitted[i]) engine.presence(SRC_TEMP + i, true, nowMs());
    if (romCount == 0) engine.presence(SRC_TEMP, false, nowMs());
  }
  if (first) {
    Serial.printf("[sensors] ADS1115 #1 (0x48, voltages): %s | ADS1115 #2 (0x49, current): %s\n",
                  engine.presenceOf(SRC_DEV_ADS_V) == Presence::Present ? "found" : "missing",
                  engine.presenceOf(SRC_DEV_ADS_I) == Presence::Present ? "found" : "missing");
    Serial.printf("[sensors] INA226 #1 (0x40, V1 0-36 V): %s | #2 (0x41): %s | #3 (0x42): %s | #4 (0x43): %s\n",
                  inaFound(1) ? "found" : "missing", inaFound(2) ? "found" : "missing", inaFound(3) ? "found" : "missing",
                  inaFound(4) ? "found" : "missing");
    Serial.printf("[sensors] DS18B20: %u found | humidity: %s\n", romCount,
                  sht.kind() == ShtKind::Sht3x ? "SHT3x" : sht.kind() == ShtKind::Sht4x ? "SHT4x" : "none");
  }
}

// Slot 0 = the main pump (D109): an INA226 shunt, or clamp 1 on ADS1115 #2 (A0) if present, else on the built-in
// ADC. Clamp 2 only with the ADS1115 (D66). The other channels in their own slots when switched on (D108).
void readCurrents(uint64_t now) {
  bool ads = engine.presenceOf(SRC_DEV_ADS_I) == Presence::Present;
  CurId m = mainCur(conf);
  curSrc[0] = m != CUR_CLAMP1 ? CurrentSource::Ina226Shunt
              : ads  ? CurrentSource::Ads
              : internalAdcOk ? CurrentSource::InternalAdc : CurrentSource::None;
  curSrc[1] = ads && conf.currentChannels > 1 ? CurrentSource::Ads : CurrentSource::None;
  curSrc[kCsClamp1] = m != CUR_CLAMP1 && ads && chConf.clamp1On(conf) ? CurrentSource::Ads : CurrentSource::None;
  for (uint8_t n = 1; n <= kInaCount; ++n)
    curSrc[kCsInaFirst + n - 1] =
        m != curOfIna(n) && chConf.inaCurrentOn(n, conf) ? CurrentSource::Ina226Shunt : CurrentSource::None;
  engine.setCurrentInternal(0, curSrc[0] == CurrentSource::InternalAdc);
  for (uint8_t slot = 0; slot < kCurrentSlots; ++slot) {
    if (curSrc[slot] != CurrentSource::Ina226Shunt) continue;
    int32_t nv = 0;
    bool sat = false;
    uint8_t n = inaOfCur(curOfSlot(slot, conf));
    Ina226& chip = inas[n ? n - 1 : 0];
    bool ok = chip.readShuntNv(nv, sat);  // no answer = no current sensor signal
    if (ok) shuntNv[slot] = nv;
    engine.shuntCurrent(slot, ok, nv, sat, now);
  }
  // ADS1115 #2 inputs: A0 = clamp 1 (slot 0, or slot 2 while pump 1 is the shunt), A1 = clamp 2.
  int8_t adsSlot[2] = {(int8_t)(curSrc[0] == CurrentSource::Ads ? 0 : curSrc[kCsClamp1] == CurrentSource::Ads ? kCsClamp1 : -1),
                       (int8_t)(curSrc[1] == CurrentSource::Ads ? 1 : -1)};
  bool internal = curSrc[0] == CurrentSource::InternalAdc;
  if (adsSlot[0] < 0 && adsSlot[1] < 0 && !internal) return;
  sensorPower(true);
  if (pins::kSensorPower >= 0) vTaskDelay(pdMS_TO_TICKS(cfg::kSensorSettleMs));
  if (ads) {
    bool ok = true;
    for (uint8_t in = 0; in < 2 && ok; ++in) {
      if (adsSlot[in] < 0) continue;
      int32_t uv;
      ok = adsI.readUv(in, AdsPga::Fsr2048, AdsRate::Sps860, uv);
      if (ok) {
        nodeUv[adsSlot[in]] = uv;
        engine.current((uint8_t)adsSlot[in], uv, now);
      }
    }
    engine.presence(SRC_DEV_ADS_I, ok, nowMs());
  } else if (internal) {
    int32_t uv;
    if (internal_adc::readUv(cfg::kInternalAdcSamples, uv)) {
      nodeUv[0] = uv;
      engine.current(0, uv, now);
    }
  }
  sensorPower(false);
}

// V1: INA226 #1 if found (and the system is not 48 V: its bus input ends at 36 V), else the divider. INA226 #2
// voltage (slot 5) when found, below 48 V. Divider 1 while INA226 #1 is V1: optional, slot 8 (D108).
// Each INA226 voltage can be switched off (D109): #1 off = V1 from divider 1.
void readVoltages(uint64_t now) {
  bool useIna = engine.presenceOf(SRC_DEV_INA) == Presence::Present && conf.nominalV != 48 && chConf.ina1V;
  bool useInaN[kInaCount] = {};  // #2..#4 bus voltage in slots 5..7 (#1 only as V1)
  for (uint8_t n = 2; n <= kInaCount; ++n) useInaN[n - 1] = inaFound(n) && conf.nominalV != 48 && chConf.inaVoltOn(n);
  bool adsOk = engine.presenceOf(SRC_DEV_ADS_V) == Presence::Present;
  bool div1 = useIna && (chConf.extra & ChannelConfig::kDiv1);
  v1Ina = useIna;
  engine.setV1Ina(useIna);  // slot 0 belongs to ina1.v or div1.v: its norm and Priority follow (D111)
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch)
    voltSrc[ch] = !conf.voltOn(ch) ? VoltSource::None
                  : ch == 0 && useIna ? VoltSource::Ina226
                  : adsOk ? VoltSource::AdsDivider : VoltSource::None;
  voltSrc[kVsInaFirst] = VoltSource::None;  // INA226 #1 is never read outside V1 in 3.5.12
  for (uint8_t n = 2; n <= kInaCount; ++n)
    voltSrc[kVsInaFirst + n - 1] = useInaN[n - 1] ? VoltSource::Ina226 : VoltSource::None;
  voltSrc[kVsDiv1] = div1 && adsOk ? VoltSource::AdsDivider : VoltSource::None;
  for (uint8_t n = 2; n <= kInaCount; ++n) {
    if (!useInaN[n - 1]) continue;
    uint8_t slot = kVsInaFirst + n - 1;
    int32_t uv;
    bool ok = inas[n - 1].readBusUv(uv);
    engine.presence(kInaDev[n - 1], ok, nowMs());
    if (ok) {
      lastVoltUv[slot] = uv;
      voltSeen[slot] = true;
      engine.voltageBus(slot, uv, now);
    }
  }
  if (useIna) {
    int32_t uv;
    bool ok = ina.readBusUv(uv);
    engine.presence(SRC_DEV_INA, ok, nowMs());
    if (ok) {
      lastVoltUv[0] = uv;
      voltSeen[0] = true;
      engine.voltageBus(0, uv, now);
    }
  }
  if (!adsOk) return;
  bool ok = true;
  for (uint8_t ch = 0; ch < kVoltChannels && ok; ++ch) {  // ch = ADS1115 #1 input
    if (!conf.voltOn(ch) || (ch == 0 && useIna && !div1)) continue;
    uint8_t slot = ch == 0 && useIna ? kVsDiv1 : ch;
    int64_t sum = 0;
    for (uint8_t i = 0; i < cfg::kVoltageAverage && ok; ++i) {
      int32_t uv;
      ok = adsV.readUv(ch, AdsPga::Fsr4096, AdsRate::Sps860, uv);
      sum += uv;
    }
    if (!ok) break;
    int32_t adc = (int32_t)(sum / cfg::kVoltageAverage);
    lastVoltUv[slot] = adc * kVoltageDivider;  // terminal voltage before calibration
    voltSeen[slot] = true;
    engine.voltage(slot, adc, now);
  }
  engine.presence(SRC_DEV_ADS_V, ok, nowMs());
}

// One two-phase cycle with t_sens raised above the other app tasks, so both phases last the same.
void waterCycle(uint64_t now) {
  if (!waterFitted || !conf.waterOn) return;
  UBaseType_t prio = uxTaskPriorityGet(nullptr);
  vTaskPrioritySet(nullptr, configMAX_PRIORITIES - 2);
  WaterSample s = measureWater(waterPins);
  vTaskPrioritySet(nullptr, prio);
  engine.water(s, now);
}

const char* waterStateName(const WaterView& w) {
  if (w.fault) return "FAULT (leak to ground, short or broken wire)";
  return w.state == WaterState::Wet ? "WATER" : w.state == WaterState::Dry ? "dry" : "unknown";
}

void waterMonitor(uint64_t now) {
  if (!waterMon || !conf.waterOn || (!waterFitted && !simOn)) return;
  WaterView w = engine.waterView(now);
  Serial.printf("[water] v1 %.3f V v2 %.3f V Rw %s state %s\n", w.v1Uv / 1e6, w.v2Uv / 1e6,
                w.fault ? "--" : w.rwOhm == kWaterOpen ? "open" : (String(w.rwOhm) + " ohm").c_str(), waterStateName(w));
}

void currentMonitor() {
  if (!curMon || curSrc[0] == CurrentSource::None) return;
  Reading r = engine.amps(0);
  if (curSrc[0] == CurrentSource::Ina226Shunt) {
    Serial.printf("[current] INA226 shunt %+.4f mV | I %s | signed %ld mA%s\n", shuntNv[0] / 1e6,
                  r.valid ? (String(r.value / 1000.0, 3) + " A").c_str() : "-- (no answer or out of range)",
                  (long)engine.signedMa(0), engine.pump(0).running ? " | pump RUNNING" : "");
    return;
  }
  Serial.printf("[current] node %.4f V | I %s | zero %.4f V | %s%s\n", nodeUv[0] / 1e6,
                r.valid ? (String(r.value / 1000.0, 2) + " A").c_str() : "-- (no sensor signal: node outside 0.5..2.0 V)", conf.zeroUv[0] / 1e6,
                curSrc[0] == CurrentSource::Ads ? "ADS1115 #2 A0" : "built-in ADC GPIO 1",
                engine.pump(0).running ? " | pump RUNNING" : "");
}

void temps(uint64_t now, bool startNow) {
  if (convPending && now >= convAtMs) {
    convPending = false;
    for (uint8_t i = 0; i < kMaxTemps; ++i) {
      if (!romFitted[i]) continue;
      int32_t mc;
      bool powerOn;
      bool ok = dsBus.read(roms[i], mc, powerOn);
      engine.presence(SRC_TEMP + i, ok, nowMs());
      if (ok && !powerOn) engine.temperature(i, mc, now);
    }
  }
  if (startNow && romCount && dsBus.startConversion()) {
    convPending = true;
    convAtMs = now + kDs18b20ConvertMs;
  } else if (startNow && romCount) {
    for (uint8_t i = 0; i < kMaxTemps; ++i)
      if (romFitted[i]) engine.presence(SRC_TEMP + i, false, nowMs());
  }
}

void humidity(uint64_t now) {
  if (sht.kind() == ShtKind::None) return;
  int32_t t, rh;
  bool ok = sht.measure(t, rh);
  engine.presence(SRC_DEV_SHT, ok, nowMs());
  if (ok) engine.humidity(rh, t, now);
}

// ---- simulation (prototype builds only) ----

#if YM_PROTOTYPE
void simTick(uint64_t now, bool second, bool tenth) {
  SimFrame f;
  sim.frame(now, f);
  engine.presence(SRC_DEV_ADS_I, true, nowMs());
  engine.setCurrentInternal(0, false);
  for (uint8_t ch = kCurrentChannels; ch < kCurrentSlots; ++ch) curSrc[ch] = CurrentSource::None;  // not simulated
  for (uint8_t ch = kVoltChannels; ch < kVoltSlots; ++ch) voltSrc[ch] = VoltSource::None;
  for (uint8_t ch = 0; ch < kCurrentChannels; ++ch) {
    curSrc[ch] = conf.currentOn(ch) ? CurrentSource::Ads : CurrentSource::None;
    if (!conf.currentOn(ch)) continue;
    nodeUv[ch] = f.currentUv[ch];
    engine.current(ch, f.currentUv[ch], now);
  }
  if (second) {
    engine.presence(SRC_DEV_ADS_V, true, nowMs());
    for (uint8_t ch = 0; ch < kVoltChannels; ++ch) {
      voltSrc[ch] = conf.voltOn(ch) ? VoltSource::AdsDivider : VoltSource::None;
      if (!conf.voltOn(ch)) continue;
      lastVoltUv[ch] = f.voltUv[ch] * kVoltageDivider;
      voltSeen[ch] = true;
      engine.voltage(ch, f.voltUv[ch], now);
    }
    for (uint8_t i = 0; i < f.temps; ++i) {
      engine.presence(SRC_TEMP + i, f.tempOk[i], nowMs());
      if (f.tempOk[i]) engine.temperature(i, f.milliC[i], now);
    }
  }
  if (tenth) {
    engine.presence(SRC_DEV_SHT, true, nowMs());
    engine.humidity(f.rhMilli, f.shtMilliC, now);
  }
  if (second && conf.waterOn) engine.water(WaterSample{f.waterV1Uv, f.waterV2Uv}, now);
}

void setSim(bool on, uint8_t scenario, uint64_t now) {
  if (on && !simOn) {
    savedConf = conf;
    savedChConf = chConf;
  }
  if (!on && simOn) {
    conf = savedConf;  // settings changed during the simulation are dropped
    chConf = savedChConf;
    engine.configure(conf, chConf);
  }
  simOn = on;
  store().setSim(on);
  engine.reset(on, false);
  convPending = false;
  if (on) {
    sim.start(scenario, now);
    log_task::post(LogEventInput::make(EV_SIM_ON).value(scenario).flag(LF_SIM));
  } else {
    log_task::post(LogEventInput::make(EV_SIM_OFF));
    probeAll(false);
  }
}
#endif

// ---- commands ----

// Label of a voltage / current slot in replies.
String voltLabel(uint8_t slot) {
  if (slot < kVoltChannels) return "V" + String(slot + 1);
  return slot == kVsDiv1 ? String("div1.v") : "ina" + String(slot - kVsInaFirst + 1) + ".v";
}
String curLabel(uint8_t slot) {
  if (slot < 2) return "pump " + String(slot + 1);
  CurId k = curOfSlot(slot, conf);
  return k == kCurIds ? String("slot ") + slot : String(chanName(chanOfCur(k)));
}

// All current slots being read get a new zero, or none (the pumps must be off, D68).
void finishZero() {
  zeroActive = false;
  SensorConfig c = conf;
  ChannelConfig cc = chConf;
  int32_t z[kCurrentSlots] = {};
  for (uint8_t ch = 0; ch < kCurrentSlots; ++ch) {
    if (curSrc[ch] == CurrentSource::None || (zeroSlot >= 0 && ch != zeroSlot)) continue;
    if (curSrc[ch] == CurrentSource::Ina226Shunt) {
      if (!shuntZeroFromSamples(zeroBuf[ch], cfg::kZeroSamples, z[ch])) {
        reply(zeroCmdId, "zero calibration refused: %s reads more than 0.5 mV across the INA226 shunt (pump running?)",
              curLabel(ch).c_str());
        return;
      }
      uint8_t n = inaOfCur(curOfSlot(ch, conf));
      InaCal k = cc.inaCal(n, c);
      k.zeroNv = z[ch];
      cc.setInaCal(n, c, k);
      continue;
    }
    if (!zeroFromSamples(zeroBuf[ch], cfg::kZeroSamples, z[ch])) {
      reply(zeroCmdId, "zero calibration refused: %s reads too far from 2.5 V (sensor missing or wired wrong?)",
            curLabel(ch).c_str());
      return;
    }
    c.zeroUv[curOfSlot(ch, conf) == CUR_CLAMP2 ? 1 : 0] = z[ch];
  }
  if (const char* why = storeConfig(c, cc)) {
    reply(zeroCmdId, "zero calibration failed: %s", why);
    return;
  }
  for (uint8_t ch = 0; ch < kCurrentSlots; ++ch) {
    if (curSrc[ch] == CurrentSource::None || (zeroSlot >= 0 && ch != zeroSlot)) continue;
    engine.clearPump(ch);  // a "run" seen with the old zero was an offset, not the pump
    LogEventInput ev = LogEventInput::make(EV_CALIBRATED, SEV_INFO, SRC_CURRENT + ch).value(z[ch]).flag(simOn ? LF_SIM : 0);
    ev.data[4] = curSrc[ch] == CurrentSource::Ina226Shunt ? CAL_SHUNT_ZERO : CAL_ZERO;
    log_task::post(ev);
    if (curSrc[ch] == CurrentSource::Ina226Shunt) Serial.printf("[sensors] %s INA226 zero %+.4f mV\n", curLabel(ch).c_str(), z[ch] / 1e6);
    else Serial.printf("[sensors] %s zero %.4f V\n", curLabel(ch).c_str(), z[ch] / 1e6);
  }
  reply(zeroCmdId, "zero calibrated");
}

void zeroTick() {
  if (!zeroActive) return;
  for (uint8_t ch = 0; ch < kCurrentSlots; ++ch)
    zeroBuf[ch][zeroCount] = curSrc[ch] == CurrentSource::Ina226Shunt ? engine.lastShuntNv(ch) : engine.lastAdcUv(ch);
  if (++zeroCount >= cfg::kZeroSamples) finishZero();
}

void handle(const Cmd& c, uint64_t now) {
  switch (c.type) {
    case CmdType::SetConfig: {
      ChannelConfig cc = chConf;
      if (c.cfg.nominalV != conf.nominalV) cc.applyNominal(c.cfg.nominalV);  // new system voltage: thresholds follow
      cc.syncFromV5(c.cfg);  // pump thresholds through the old fields: pump 1 and clamp 2, as in 3.5.11
      if (const char* why = storeConfig(c.cfg, cc)) {
        reply(c.id, "settings rejected: %s", why);
        break;
      }
      log_task::post(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_SENSORS));
      reply(c.id, simOn ? "sensor settings applied (simulation: not saved)" : "sensor settings saved");
      break;
    }
    case CmdType::SetChannels: {
      if (const char* why = storeConfig(conf, c.cc)) {
        reply(c.id, "settings rejected: %s", why);
        break;
      }
      log_task::post(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_SENSORS));
      reply(c.id, simOn ? "channel settings applied (simulation: not saved)" : "channel settings saved");
      break;
    }
    case CmdType::Zero: {
      // The owner presses it with the pumps off (D68). A wrong zero itself can look like a running pump,
      // so "running" is not a reason to refuse; the result must lie within 2.5 V +-0.1 V instead.
      // c.a = 0: all channels being read; slot + 1: that channel only (D109).
      int8_t only = c.a ? (int8_t)(c.a - 1) : -1;
      bool any = false;
      const char* deaf = nullptr;
      for (uint8_t ch = 0; ch < kCurrentSlots; ++ch) {
        if (curSrc[ch] == CurrentSource::None || (only >= 0 && ch != only)) continue;
        any = true;
        if (curSrc[ch] == CurrentSource::Ina226Shunt && engine.presenceOf(SRC_CURRENT + ch) == Presence::Missing)
          deaf = kInaName[inaOfCur(curOfSlot(ch, conf)) - 1];
      }
      if (!any && only >= 0) reply(c.id, "zero calibration refused: %s is not being read", only < kCurrentSlots ? curLabel(only).c_str() : "channel");
      else if (!any) reply(c.id, "zero calibration refused: no current ADC (ADS1115 #2 or built-in)");
      else if (deaf) reply(c.id, "zero calibration refused: %s does not answer", deaf);
      else if (zeroActive) reply(c.id, "zero calibration already running");
      else {
        zeroActive = true;
        zeroSlot = only;
        zeroCmdId = c.id;
        zeroCount = 0;
      }
      break;
    }
    case CmdType::VoltCal: {
      uint8_t ch = c.a;
      int32_t gain = 0;
      if (ch >= kVoltSlots || (ch < kVoltChannels && !conf.voltOn(ch)) || !voltSeen[ch] || !engine.volt(ch).valid) {
        reply(c.id, "calibration refused: %s has no reading", ch < kVoltSlots ? voltLabel(ch).c_str() : "channel");
      } else if (!gainFromReference(lastVoltUv[ch], c.v, chConf.voltOf(ch, conf).offsetMv, gain)) {
        reply(c.id, "calibration refused: reference %ld mV is more than 20%% away from the reading", (long)c.v);
      } else {
        SensorConfig n = conf;
        ChannelConfig nc = chConf;
        if (ch < kVoltChannels) n.volt[ch].gainPpm = gain;
        else nc.volt[ch - kVoltChannels].gainPpm = gain;
        if (const char* why = storeConfig(n, nc)) {
          reply(c.id, "calibration failed: %s", why);
          break;
        }
        LogEventInput ev = LogEventInput::make(EV_CALIBRATED, SEV_INFO, SRC_VOLT + ch).value(gain).flag(simOn ? LF_SIM : 0);
        ev.data[4] = CAL_GAIN;
        log_task::post(ev);
        reply(c.id, "%s gain %.6f", voltLabel(ch).c_str(), gain / 1e6);
      }
      break;
    }
    case CmdType::CurrentCal: {
      uint8_t ch = c.a < kCurrentSlots ? c.a : 0;
      int32_t gain = 0;
      int32_t raw = engine.shuntRawMa(ch);
      String l = curLabel(ch);
      bool clamp = curSrc[ch] == CurrentSource::Ads || curSrc[ch] == CurrentSource::InternalAdc;  // D109
      if (clamp) raw = engine.clampRawMa(ch);
      if (curSrc[ch] == CurrentSource::None) {
        reply(c.id, "calibration refused: %s is not being read", l.c_str());
      } else if (!engine.amps(ch).valid) {
        reply(c.id, "calibration refused: %s has no current reading", l.c_str());
      } else if (!currentGainFromReference(raw, c.v, gain)) {
        if (raw < 100) reply(c.id, "calibration refused: %s draws less than 0.1 A (switch the load on)", l.c_str());
        else reply(c.id, "calibration refused: reference %ld mA is more than 20%% away from the reading", (long)c.v);
      } else {
        SensorConfig n = conf;
        ChannelConfig nc = chConf;
        CurId k = curOfSlot(ch, conf);
        if (clamp) nc.clampGainPpm[k == CUR_CLAMP2 ? 1 : 0] = gain;
        else {
          uint8_t in = inaOfCur(k);
          InaCal ik = nc.inaCal(in, n);
          ik.gainPpm = gain;
          nc.setInaCal(in, n, ik);
        }
        if (const char* why = storeConfig(n, nc)) {
          reply(c.id, "calibration failed: %s", why);
          break;
        }
        LogEventInput ev = LogEventInput::make(EV_CALIBRATED, SEV_INFO, SRC_CURRENT + ch).value(gain).flag(simOn ? LF_SIM : 0);
        ev.data[4] = CAL_GAIN;
        log_task::post(ev);
        reply(c.id, "%s current gain %.6f", l.c_str(), gain / 1e6);
      }
      break;
    }
    case CmdType::SaveDay:
      saveDay(c.a != 0);
      reply(c.id, "day summary saved");
      break;
    case CmdType::LogCleared:
      engine.forgetRecorded();
      reply(c.id, "last recorded values forgotten");
      break;
    case CmdType::SetBoth: {  // one card of the page (D109): both blocks as edited
      if (const char* why = storeConfig(c.cfg, c.cc)) {
        reply(c.id, "not saved: %s", why);
        break;
      }
      log_task::post(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_SENSORS));
      reply(c.id, simOn ? "saved (simulation: until it ends)" : "saved");
      break;
    }
    case CmdType::Probe: {  // "Check again" on the page (D109)
      probeAll(false);
      auto st = [](uint32_t dev) { return engine.presenceOf(dev) == Presence::Present ? "found" : "not found"; };
      reply(c.id, "checked: INA226 #1 %s, #2 %s, #3 %s, #4 %s, ADS1115 #1 %s, ADS1115 #2 %s, SHT31 %s, DS18B20 %u",
            st(SRC_DEV_INA), st(SRC_DEV_INA2), st(SRC_DEV_INA3), st(SRC_DEV_INA4), st(SRC_DEV_ADS_V), st(SRC_DEV_ADS_I),
            st(SRC_DEV_SHT), romCount);
      break;
    }
    case CmdType::RenumberTemps:
      if (simOn) {
        reply(c.id, "not during the simulation");
        break;
      }
      reply(c.id, "temperature sensors renumbered: %u found, T1 = lowest ROM", renumberTemps());
      break;
#if YM_PROTOTYPE
    case CmdType::SimOn:
      setSim(true, c.a, now);
      reply(c.id, "simulation on, scenario %s", simScenarioName(c.a));
      break;
    case CmdType::SimOff:
      if (simOn) setSim(false, 0, now);
      reply(c.id, "simulation off");
      break;
#endif
  }
}

// Configured now (D108) and seen at least once since start: the channel is in the server description; a channel
// that stops answering stays there (value null) until the next start.
void updateListed(Snapshot& s) {
  bool ads1 = s.adsVolt == Presence::Present, ina1 = s.ina == Presence::Present;
  bool below48 = conf.nominalV != 48;
  auto clamp = [&](CurId k) {
    uint8_t slot = slotOfCur(k, conf);
    return curSrc[slot] == CurrentSource::Ads || curSrc[slot] == CurrentSource::InternalAdc;
  };
  bool cfgd[kChanCount] = {};
  bool now[kChanCount] = {};
  cfgd[CH_INA1_V] = below48 && chConf.ina1V;
  now[CH_INA1_V] = ina1 && v1Ina;
  cfgd[CH_INA1_I] = chConf.inaCurrentOn(1, conf);
  now[CH_INA1_I] = ina1 && s.currentPresence[slotOfCur(CUR_INA1, conf)] == Presence::Present;
  for (uint8_t n = 2; n <= kInaCount; ++n) {
    bool f = s.inaN[n - 1] == Presence::Present;
    ChanId v = (ChanId)(CH_INA1_V + 2 * (n - 1)), i = (ChanId)(v + 1);
    cfgd[v] = below48 && chConf.inaVoltOn(n);
    now[v] = f;
    cfgd[i] = chConf.inaCurrentOn(n, conf);
    now[i] = f && s.currentPresence[slotOfCur(curOfIna(n), conf)] == Presence::Present;
  }
  cfgd[CH_DIV1_V] = !v1Ina || (chConf.extra & ChannelConfig::kDiv1);
  now[CH_DIV1_V] = ads1;
  for (uint8_t ch = 1; ch < kVoltChannels; ++ch) {
    cfgd[CH_DIV1_V + ch] = conf.voltOn(ch);
    now[CH_DIV1_V + ch] = ads1;
  }
  cfgd[CH_CLAMP1_I] = clamp(CUR_CLAMP1);
  now[CH_CLAMP1_I] = s.currentPresence[slotOfCur(CUR_CLAMP1, conf)] == Presence::Present;
  cfgd[CH_CLAMP2_I] = clamp(CUR_CLAMP2);
  now[CH_CLAMP2_I] = s.currentPresence[1] == Presence::Present;
  for (uint8_t i = 0; i < kMaxTemps; ++i) cfgd[CH_T1 + i] = now[CH_T1 + i] = s.tempFitted[i];
  cfgd[CH_SHT_T] = cfgd[CH_SHT_H] = true;
  now[CH_SHT_T] = now[CH_SHT_H] = s.sht == Presence::Present;
  cfgd[CH_W1] = now[CH_W1] = s.waterFitted && conf.waterOn;
  for (uint8_t i = 0; i < kChanCount; ++i) {
    if (cfgd[i] && now[i]) seen[i] = true;
    s.listed[i] = cfgd[i] && seen[i];
  }
}

void publish() {
  Snapshot s = {};
#if YM_PROTOTYPE
  s.sim = simOn;
  s.scenario = sim.scenario();
#endif
  s.adsVolt = engine.presenceOf(SRC_DEV_ADS_V);
  s.adsCurrent = engine.presenceOf(SRC_DEV_ADS_I);
  s.sht = engine.presenceOf(SRC_DEV_SHT);
  s.ina = engine.presenceOf(SRC_DEV_INA);
  s.ina2 = engine.presenceOf(SRC_DEV_INA2);
  for (uint8_t n = 1; n <= kInaCount; ++n) s.inaN[n - 1] = engine.presenceOf(kInaDev[n - 1]);
  memcpy(s.voltSource, voltSrc, sizeof(voltSrc));
  memcpy(s.currentSource, curSrc, sizeof(curSrc));
  memcpy(s.nodeUv, nodeUv, sizeof(nodeUv));
  memcpy(s.shuntNv, shuntNv, sizeof(shuntNv));
  memcpy(s.voltRawUv, lastVoltUv, sizeof(lastVoltUv));
  s.temps = simOn ? 1 : romCount;
  for (uint8_t i = 0; i < kMaxTemps; ++i) {
    s.tempFitted[i] = simOn ? i == 0 : romFitted[i];
    memcpy(s.rom[i], roms[i], 8);
    s.tempPresence[i] = engine.presenceOf(SRC_TEMP + i);
    s.temp[i] = engine.temp(i);
    s.tempAlarm[i] = engine.alarmActive(SRC_TEMP + i);
  }
  for (uint8_t ch = 0; ch < kVoltSlots; ++ch) {
    s.volt[ch] = engine.volt(ch);
    s.voltAlarm[ch] = engine.alarmActive(SRC_VOLT + ch);
    s.noVolt[ch] = engine.noVoltage(ch);
  }
  uint64_t now = nowMs();
  for (uint8_t ch = 0; ch < kCurrentSlots; ++ch) {
    s.signedMa[ch] = engine.signedMa(ch);
    s.currentPresence[ch] = engine.presenceOf(SRC_CURRENT + ch);
    s.amps[ch] = engine.amps(ch);
    const PumpState& p = engine.pump(ch);
    s.pumpRunning[ch] = p.running;
    s.pumpRunS[ch] = p.running ? (uint32_t)((now - p.startMs) / 1000) : 0;
    s.pumpPeakMa[ch] = p.running ? p.peakMa : 0;
  }
  s.rh = engine.rh();
  s.enclosure = engine.enclosureTemp();
  s.water = engine.waterView(now);
  s.waterFitted = waterFitted;
  s.today = engine.day().current();
  for (uint8_t ch = 0; ch < kCurrentSlots; ++ch) {
    s.pumpRunsToday[ch] = ch < 2 ? s.today.pumpCount[ch] : engine.runsToday(ch);
    s.pumpSecToday[ch] = ch < 2 ? s.today.pumpSec[ch] : engine.secToday(ch);
  }
  s.cfg = conf;
  s.cc = chConf;
  s.v1Ina = v1Ina;
  updateListed(s);
  for (uint8_t i = 0; i < kChanCount; ++i) s.rangeOut[i] = engine.outOfRange(chanSrc((ChanId)i, conf, v1Ina));
  xSemaphoreTake(mtx, portMAX_DELAY);
  snap = s;
  xSemaphoreGive(mtx);
}

}  // namespace

bool begin() {
  mtx = xSemaphoreCreateMutex();
  namesMtx = xSemaphoreCreateMutex();
  queue = xQueueCreate(cfg::kQueueSensCmd, sizeof(Cmd));
  if (!mtx || !namesMtx || !queue) return false;
  uint8_t b[SensorConfig::kPackedSize + 1];
  size_t n = sizeof(b);
  if (storage::settings().getBlob(Key::SensorCfg, b, n) && !conf.unpack(b, n))
    Serial.println("WARNING: stored sensor settings unreadable; using defaults");
  uint8_t rb[RomSlots::kPackedSize + 1];
  n = sizeof(rb);
  if (storage::settings().getBlob(Key::TempRoms, rb, n) && !romSlots.unpack(rb, n))
    Serial.println("WARNING: stored DS18B20 numbers unreadable; numbering again");
  // Channel blocks ch (D108), ch2 (D109), ch3 (D111): migration from older firmware and the way back from 3.5.x.
  ChannelLoad ld = store().loadChannels(conf, romSlots.used, chConf);
  for (const char* m : ld.notes)
    if (m) Serial.printf("[sensors] %s\n", m);
  bool dirty = ld.dirty;
  {  // main pump into the v5 block (and mainIna2); written only if that changes it
    SensorConfig c5 = conf;
    chConf.mirrorToV5(c5);
    uint8_t a5[SensorConfig::kPackedSize], b5[SensorConfig::kPackedSize];
    conf.pack(a5);
    c5.pack(b5);
    if (memcmp(a5, b5, sizeof(a5)) != 0 && !c5.validate() && !store().saveSensor(c5))
      Serial.println("[sensors] sensor settings not saved");
    if (!c5.validate()) conf = c5;
    chConf.v5Src = conf.current1Src;
    chConf.v5OnMa = conf.pumpOnMa;
    chConf.v5OffMa = conf.pumpOffMa;
    chConf.v5OnMs = conf.pumpOnMs;
    chConf.v5OffMs = conf.pumpOffMs;
  }
  chConf.pumpsFromPrio();
  if (dirty && !store().saveChannels(chConf)) Serial.println("[sensors] channel settings not saved");
  {  // old names, names up to 32 bytes and words (D111); a name changed by 3.5.x after a rollback wins (section 13.4)
    ChannelStore::LabelLoad ll = store().loadLabels(conf.names, names, labels);
    if (ll.oldBad) Serial.println("WARNING: stored channel names unreadable");
    if (ll.namesBad) Serial.println("WARNING: stored channel names (32 bytes) unreadable");
    if (ll.wordsBad) Serial.println("WARNING: stored channel words unreadable");
    if (ll.tookOld) Serial.println("[sensors] channel names changed by older firmware: taken from there");
    if (!ll.saved) Serial.println("[sensors] channel names not saved");
  }
  engine.configure(conf, chConf);
  engine.setMissingGate(missingGate, nullptr);
  engine.reset(false, true);
  uint8_t d[ysum::DayAccumulator::kStateSize + 1];
  n = sizeof(d);
  if (storage::settings().getBlob(Key::SumToday, d, n) && engine.day().restore(d, n))
    Serial.printf("[sensors] day summary restored (day %lu)\n", (unsigned long)engine.day().day());
  if (pins::kSensorPower >= 0) {
    pinMode(pins::kSensorPower, OUTPUT);
    sensorPower(false);
  }
  owBits.begin();
  internalAdcOk = internal_adc::begin(pins::kCurrentAdc);
  waterFitted = waterPins.begin();
  publish();
  return true;
}

// Last recorded value of each channel from the log, newest record first (D100). Nothing is written. Short chunks:
// the log lock is never held long and other tasks on the core get their turn.
// At most cfg::kRestoreMaxMs (D111 section 12.1: the edges at start must come within 60 s of the boot); it stops
// earlier once every voltage channel switched on and every pinned DS18B20 has its value. A channel whose value was
// not found writes a reference record, as a channel without records (D100).
bool restoredAll() {
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch)
    if (conf.voltOn(ch) && !engine.restored(SRC_VOLT + ch)) return false;
  for (uint8_t i = 0; i < kMaxTemps; ++i)
    if ((romSlots.used >> i & 1) && !engine.restored(SRC_TEMP + i)) return false;
  return true;
}

void restoreRecorded() {
  uint64_t t0 = nowMs();
  uint32_t n = 0, before = 0;
  bool all = false;
  do {
    rtos::watchdogFeed();
    before = log_task::scanBack(before, cfg::kRestoreChunk, [](const LogRecord& r, void* p) {
      ++*static_cast<uint32_t*>(p);
      engine.restoreRecord(r.type, r.flags, r.source, (int32_t)getU32(r.data));
      return true;
    }, &n);
    all = restoredAll();
    vTaskDelay(1);
  } while (before && !all && nowMs() - t0 < cfg::kRestoreMaxMs);
  Serial.printf("[sensors] last recorded values: %lu log records read in %lu ms%s; uptime %lu s\n", (unsigned long)n,
                (unsigned long)(nowMs() - t0), !before ? "" : all ? " (all found)" : " (time limit)",
                (unsigned long)(esp_timer_get_time() / 1000000));
}

// Stand check of G1 (D111 section 12.1 item 4): USB log line with the uptime at which each channel with Priority
// and a norm is first evaluated in this boot (REFERENCE lines come from log_task). The first 180 s only.
void printFirstEvaluated() {
  static uint32_t seen = 0;
  static bool done = false;
  if (done) return;
  uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000);
  for (uint8_t i = 0; i < kChanCount; ++i) {
    if (seen >> i & 1) continue;
    if (!engine.normEvaluated(chanSrc((ChanId)i, conf, v1Ina))) continue;
    seen |= 1u << i;
    Serial.printf("[G1] %s evaluated at uptime %lu s\n", chanName((ChanId)i), (unsigned long)up);
  }
  if (up > 180) done = true;
}

void taskFn(void*) {
  rtos::watchdogSubscribe();
  restoreRecorded();
  wire_i2c::begin(pins::kI2cSda, pins::kI2cScl, cfg::kI2cHz);
  probeAll(true);
  TickType_t wake = xTaskGetTickCount();
  uint64_t start = nowMs();
  uint64_t lastV = start, lastT = start, lastH = start - cfg::kHumidityEveryMs, lastProbe = start, lastSave = start;
  uint64_t lastRoll = start, lastWater = start;
  temps(start, true);
  for (;;) {
    rtos::watchdogFeed();
    uint64_t now = nowMs();
    Cmd c;
    while (xQueueReceive(queue, &c, 0) == pdTRUE) handle(c, now);
    bool second = now - lastV >= cfg::kVoltageEveryMs;
    bool tenth = now - lastH >= cfg::kHumidityEveryMs;
#if YM_PROTOTYPE
    if (simOn) simTick(now, second, tenth);
#endif
    if (!simOn) {
      readCurrents(now);
      if (second) readVoltages(now);
      bool startT = now - lastT >= cfg::kTempEveryMs;
      temps(now, startT);
      if (startT) lastT = now;
      if (tenth) humidity(now);
      if (now - lastProbe >= cfg::kReprobeEveryMs) {
        lastProbe = now;
        probeAll(false);
      }
    }
    if (!simOn && now - lastWater >= (uint64_t)conf.waterPeriodS * 1000) {
      lastWater = now;
      waterCycle(now);
      waterMonitor(now);
    } else if (simOn && second) {
      waterMonitor(now);
    }
    if (second) {
      lastV = now;
      currentMonitor();
      printFirstEvaluated();
    }
    if (tenth) lastH = now;
    zeroTick();
    engine.tick(nowMs(), log_task::lastAppendMs());  // value missing 30 s ends a norm; life sign (D111)
    if (now - lastRoll >= 1000) {
      lastRoll = now;
      ysum::DayRecord closed;
      if (engine.day().roll(time_svc::nowUtc(), time_svc::stamp().trust, closed)) {
        bool ok = log_task::appendSummary(closed);
        Serial.printf("[sensors] day %lu closed: pump %u runs %lu s, V1 %u..%u mV%s\n", (unsigned long)closed.day,
                      closed.pumpCount[0], (unsigned long)closed.pumpSec[0], closed.vMinMv, closed.vMaxMv,
                      ok ? "" : " (NOT STORED)");
        saveDay(false);
      }
    }
    if (now - lastSave >= cfg::kDaySaveEveryMs) {
      lastSave = now;
      saveDay(false);
    }
    publish();
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(cfg::kSensorTickMs));
  }
}

Snapshot snapshot() {
  xSemaphoreTake(mtx, portMAX_DELAY);
  Snapshot s = snap;
  xSemaphoreGive(mtx);
  return s;
}

namespace {
bool send(CmdType t, String& out, uint8_t a, int32_t v, const SensorConfig* c, const ChannelConfig* cc,
          uint32_t timeoutMs) {
  static Cmd cmd;  // large: keep it off small stacks; callers are serialised by the queue send below
  static SemaphoreHandle_t reqMtx = xSemaphoreCreateMutex();
  xSemaphoreTake(reqMtx, portMAX_DELAY);
  cmd = Cmd();
  cmd.type = t;
  cmd.a = a;
  cmd.v = v;
  cmd.id = nextId++;
  if (c) cmd.cfg = *c;
  if (cc) cmd.cc = *cc;
  uint32_t id = cmd.id;
  bool sent = xQueueSend(queue, &cmd, pdMS_TO_TICKS(200)) == pdTRUE;
  xSemaphoreGive(reqMtx);
  if (!sent) {
    out = "sensor task busy";
    return false;
  }
  uint32_t start = millis();
  for (;;) {
    xSemaphoreTake(mtx, portMAX_DELAY);
    bool done = replyId == id;
    if (done) out = replyText;
    xSemaphoreGive(mtx);
    if (done) return true;
    if (millis() - start >= timeoutMs) {
      out = "no answer from the sensor task";
      return false;
    }
    rtos::watchdogFeed();
    delay(20);
  }
}
}  // namespace

bool request(CmdType t, String& out, uint8_t a, int32_t v, const SensorConfig* c, uint32_t timeoutMs) {
  return send(t, out, a, v, c, nullptr, timeoutMs);
}

bool requestSettings(const SensorConfig& c, const ChannelConfig& cc, String& out) {
  return send(CmdType::SetBoth, out, 0, 0, &c, &cc, 5000);
}

bool requestChannels(const ChannelConfig& cc, String& out) {
  return send(CmdType::SetChannels, out, 0, 0, nullptr, &cc, 5000);
}

Reading channelValue(const Snapshot& s, ChanId id) {
  char t = chanType(id);
  if (t == 'v') return s.volt[chanSlot(id, s.cfg, s.v1Ina)];
  if (t == 'i') return s.amps[chanSlot(id, s.cfg, s.v1Ina)];
  if (id >= CH_T1 && id <= CH_T8) return s.temp[id - CH_T1];
  if (id == CH_SHT_T) return s.enclosure;
  if (id == CH_SHT_H) return s.rh;
  Reading r;
  const WaterView& w = s.water;
  r.valid = s.waterFitted && s.cfg.waterOn && w.measured && !w.fault && w.state != WaterState::Unknown;
  r.value = w.state == WaterState::Wet ? 1000 : 0;
  return r;
}

void channelNames(ChannelNames& out) {
  SensorConfig c = snapshot().cfg;
  xSemaphoreTake(namesMtx, portMAX_DELAY);
  out = names;
  xSemaphoreGive(namesMtx);
  for (uint8_t ch = 1; ch < kVoltChannels; ++ch) out.set((ChanId)(CH_DIV1_V + ch), c.names[ch - 1]);
}

void channelLabels(ChannelLabels& out) {
  SensorConfig c = snapshot().cfg;
  xSemaphoreTake(namesMtx, portMAX_DELAY);
  out = labels;
  for (uint8_t i = 0; i < kChanCount; ++i) {  // no name of 3.6.0: the old 20-byte one (3.5.x), if any
    if (out.name[i][0]) continue;
    ChanId id = (ChanId)i;
    const char* n = id > CH_DIV1_V && id <= CH_DIV4_V ? c.names[id - CH_DIV1_V - 1] : names.of(id);
    strlcpy(out.name[i], n, sizeof(out.name[i]));
  }
  xSemaphoreGive(namesMtx);
}

bool setChannelLabel(ChanId id, const char* name, const ChannelWords& words, String& out) {
  if (id >= kChanCount) {
    out = "unknown channel";
    return false;
  }
  static ChannelNames old;  // under namesMtx; t_web only
  static ChannelLabels next;
  xSemaphoreTake(namesMtx, portMAX_DELAY);
  next = labels;
  strlcpy(next.name[id], name, sizeof(next.name[id]));
  next.words[id] = words;
  bool ok = store().saveLabels(next);  // simulation: nothing is written (D62)
  if (ok) labels = next;
  old = names;
  xSemaphoreGive(namesMtx);
  if (!ok) {
    out = "names not saved";
    return false;
  }
  // The old 20-byte name follows (cut on a UTF-8 boundary): 3.5.x after a rollback and the v1 description.
  static ChannelNames now;
  now = old;
  now.set(id, name);
  if (memcmp(now.n, old.n, sizeof(now.n)) != 0 && !setChannelNames(now, out)) return false;
  out = "saved";
  return true;
}

bool setChannelNames(const ChannelNames& n, String& out) {
  xSemaphoreTake(namesMtx, portMAX_DELAY);
  bool ok = store().saveOldNames(n);  // simulation: nothing is written (D62)
  if (ok) names = n;
  xSemaphoreGive(namesMtx);
  if (!ok) {
    out = "names not saved";
    return false;
  }
  SensorConfig c = snapshot().cfg;  // V2..V4 names live in the v5 block (3.5.11 shows them)
  bool v5 = false;
  for (uint8_t ch = 1; ch < kVoltChannels; ++ch)
    if (strncmp(c.names[ch - 1], n.of((ChanId)(CH_DIV1_V + ch)), kNameLen) != 0) {
      strlcpy(c.names[ch - 1], n.of((ChanId)(CH_DIV1_V + ch)), sizeof(c.names[0]));
      v5 = true;
    }
  if (v5 && (!request(CmdType::SetConfig, out, 0, 0, &c) || !out.startsWith("sensor settings"))) return false;
  out = "names saved";
  return true;
}

void saveDayForRestart() {
  String r;
  request(CmdType::SaveDay, r, 1, 0, nullptr, 1000);
}

#if YM_PROTOTYPE
namespace {

const char* presName(Presence p) {
  switch (p) {
    case Presence::Present: return "ok";
    case Presence::Missing: return "missing";
    case Presence::Lost: return "LOST";
    default: return "?";
  }
}

String milli(const Reading& r, int decimals, const char* unit) {
  return r.valid ? String(r.value / 1000.0, decimals) + unit : String("--");
}

void printStatus(Print& out) {
  Snapshot s = snapshot();
  out.printf("[sensors] %s | ADS V %s | ADS I %s | INA226 %s | SHT %s | DS18B20 %u | profile %s\n",
             s.sim ? (String("SIMULATION ") + simScenarioName(s.scenario)).c_str() : "hardware", presName(s.adsVolt),
             presName(s.adsCurrent), presName(s.ina), presName(s.sht), s.temps, log_task::getProfile() ? "debug" : "work");
  out.printf("[sensors]   V1 source %s | pump 1 source %s\n",
             s.voltSource[0] == VoltSource::Ina226 ? "INA226 (0-36 V)" : s.voltSource[0] == VoltSource::AdsDivider ? "ADS1115 #1 + 21:1 divider (0-69 V)" : "none",
             s.currentSource[0] == CurrentSource::Ads ? "ADS1115 #2 A0" : s.currentSource[0] == CurrentSource::InternalAdc ? "built-in ADC GPIO 1" : "none");
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch) {
    if (!s.cfg.voltOn(ch)) continue;
    out.printf("[sensors]   V%u %-20s %s%s\n", ch + 1, ch ? s.cfg.names[ch - 1] : "(pump supply)",
               milli(s.volt[ch], 2, " V").c_str(), s.noVolt[ch] ? "  NO VOLTAGE" : s.voltAlarm[ch] ? "  ALARM" : "");
  }
  for (uint8_t ch = 0; ch < s.cfg.currentChannels; ++ch)
    out.printf("[sensors]   pump %u  %s  %s%s\n", ch + 1, milli(s.amps[ch], 2, " A").c_str(),
               s.pumpRunning[ch] ? "RUNNING " : "stopped", s.pumpRunning[ch] ? (String(s.pumpRunS[ch]) + " s").c_str() : "");
  for (uint8_t i = 0; i < kMaxTemps; ++i)
    if (s.tempFitted[i])
      out.printf("[sensors]   T%u %s%s\n", i + 1, milli(s.temp[i], 1, " C").c_str(), s.tempAlarm[i] ? "  ALARM" : "");
  for (uint8_t i = 0; i < kChanCount; ++i)
    if (s.listed[i]) {
      Reading r = channelValue(s, (ChanId)i);
      out.printf("[sensors]   channel %-8s src 0x%02lx %s\n", chanName((ChanId)i),
                 (unsigned long)chanSrc((ChanId)i, s.cfg, s.v1Ina), r.valid ? String(r.value).c_str() : "--");
    }
  out.printf("[sensors]   water: %s, Rw %s\n", !s.waterFitted ? "not fitted" : !s.cfg.waterOn ? "off" : waterStateName(s.water),
             s.water.rwOhm == kWaterOpen ? "open" : (String(s.water.rwOhm) + " ohm").c_str());
  out.printf("[sensors]   humidity %s, enclosure %s\n", milli(s.rh, 1, " %RH").c_str(), milli(s.enclosure, 1, " C").c_str());
  const ysum::DayRecord& d = s.today;
  out.printf("[sensors]   today (day %lu): pump %u runs, %lu s | V1 %s..%s mV | flags %u\n", (unsigned long)d.day,
             d.pumpCount[0], (unsigned long)d.pumpSec[0], d.vMinMv == ysum::kNoMv ? "--" : String(d.vMinMv).c_str(),
             d.vMaxMv == ysum::kNoMv ? "--" : String(d.vMaxMv).c_str(), d.flags);
}

void printSummaries(Print& out) {
  std::vector<ysum::DayRecord> v;
  log_task::readSummaries(v);
  out.printf("[summary] %u stored day(s)\n", (unsigned)v.size());
  size_t from = v.size() > 10 ? v.size() - 10 : 0;
  for (size_t i = from; i < v.size(); ++i)
    out.printf("[summary]   %s: pump %u runs %lu s | V1 %u..%u mV | RH avg %u max %u | T1 %d..%d C | flags %u\n",
               time_svc::iso(v[i].day * 86400).substring(0, 10).c_str(), v[i].pumpCount[0], (unsigned long)v[i].pumpSec[0],
               v[i].vMinMv, v[i].vMaxMv, v[i].rhAvg, v[i].rhMax, v[i].tMin, v[i].tMax, v[i].flags);
}

}  // namespace
#endif

bool handleCommand(const String& line, Print& out) {
#if YM_PROTOTYPE
  String w[4];
  int n = 0, i = 0, len = line.length();
  while (i < len && n < 4) {
    while (i < len && line[i] == ' ') ++i;
    int st = i;
    while (i < len && (line[i] != ' ' || n == 3)) ++i;  // the 4th word keeps spaces (names)
    if (i > st) w[n++] = line.substring(st, i);
  }
  if (!n) return false;
  String r;
  if (w[0] == "sensors") {
    printStatus(out);
  } else if (w[0] == "summary") {
    printSummaries(out);
  } else if (w[0] == "sim") {
    uint8_t sc = SIM_NORMAL;
    if (w[1] == "off") request(CmdType::SimOff, r);
    else if (w[1] == "on" && (n < 3 || simScenarioFromName(w[2].c_str(), sc))) request(CmdType::SimOn, r, sc);
    else out.println("usage: sim on [normal|longrun|faults] | sim off");
  } else if (w[0] == "zero") {
    request(CmdType::Zero, r);
  } else if (w[0] == "vcal") {
    long ch = w[1].toInt(), mv = w[2].toInt();
    if (n != 3 || ch < 1 || ch > 4 || mv <= 0) out.println("usage: vcal <channel 1-4> <reference mV>");
    else request(CmdType::VoltCal, r, (uint8_t)(ch - 1), mv);
  } else if (w[0] == "vchan") {
    long ch = w[1].toInt();
    if (n < 3 || ch < 2 || ch > 4 || (w[2] != "on" && w[2] != "off")) {
      out.println("usage: vchan <2-4> on|off [name]");
      return true;
    }
    SensorConfig c = snapshot().cfg;
    if (w[2] == "on") c.voltEnabled |= (uint8_t)(1 << (ch - 1));
    else c.voltEnabled &= (uint8_t)~(1 << (ch - 1));
    if (n == 4) strlcpy(c.names[ch - 2], w[3].c_str(), sizeof(c.names[0]));
    request(CmdType::SetConfig, r, 0, 0, &c);
  } else if (w[0] == "i2cscan") {
    String found;
    for (uint8_t addr = 1; addr < 127; ++addr)
      if (bus.probe(addr)) found += String(found.length() ? ", " : "") + "0x" + String(addr, HEX);
    out.printf("[i2c] found: %s\n", found.length() ? found.c_str() : "nothing");
    if (bus.probe(kInaAddr)) {  // raw INA226 registers, for wiring and chip checks
      String regs;
      for (uint8_t reg : {0x00, 0x01, 0x02, 0xFE, 0xFF}) {
        uint8_t b[2] = {0, 0};
        bool ok = bus.write(kInaAddr, &reg, 1) && bus.read(kInaAddr, b, 2);
        regs += " " + String(reg, HEX) + "=" + (ok ? String((b[0] << 8) | b[1], HEX) : String("err"));
      }
      out.printf("[i2c] 0x40 registers:%s\n", regs.c_str());
    }
  } else if (w[0] == "watermon") {
    waterMon = w[1] != "off";
    out.printf("[water] monitor %s\n", waterMon ? "on (every cycle)" : "off");
  } else if (w[0] == "curmon") {
    curMon = w[1] != "off";
    out.printf("[current] monitor %s\n", curMon ? "on (every second)" : "off");
  } else if (w[0] == "sensdefaults") {
    SensorConfig c;
    request(CmdType::SetConfig, r, 0, 0, &c);
  } else if (w[0] == "profile") {
    if (w[1] != "work" && w[1] != "debug") out.println("usage: profile work|debug");
    else out.println(log_task::setProfile(w[1] == "work" ? PROFILE_WORK : PROFILE_DEBUG) ? "[log] profile saved"
                                                                                          : "[log] profile not saved");
  } else {
    return false;
  }
  return true;
#else
  (void)line;
  (void)out;
  return false;
#endif
}

}  // namespace sensors
