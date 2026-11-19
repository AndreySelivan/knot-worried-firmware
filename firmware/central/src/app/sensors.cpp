#include "sensors.h"

#include <esp_timer.h>
#include <freertos/semphr.h>

#include <atomic>
#include <vector>

#include "../app_config.h"
#include "../board_pins.h"
#include "../core/ads1115.h"
#include "../core/ina226.h"
#include "../core/onewire.h"
#include "../core/sht.h"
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
Ina226 ina(bus);
bool internalAdcOk = false;
GpioWaterPins waterPins(pins::kWaterDriveA, pins::kWaterDriveB, pins::kWaterSense);
bool waterFitted = false;
#if YM_PROTOTYPE
bool waterMon = true;  // '[water] ...' line every cycle (serial 'watermon off')
bool curMon = true;  // print node voltage and current of channel 1 every second (serial 'curmon off')
#else
constexpr bool waterMon = false, curMon = false;  // release: no per-cycle serial lines (D86)
#endif
CurrentSource curSrc[kCurrentChannels] = {};
VoltSource voltSrc[kVoltChannels] = {};
int32_t nodeUv[kCurrentChannels] = {};
GpioOneWire owBits(pins::kOneWire);
OneWire ow(owBits);
Ds18b20Bus dsBus(ow);
uint8_t roms[kMaxTemps][8];
uint8_t romCount = 0;
bool convPending = false;
uint64_t convAtMs = 0;

void sink(void*, const LogEventInput& ev) { log_task::post(ev); }
bool missingGate(void*, uint32_t dev) {
  static MissingDaily daily(storage::mainKv());
  return daily.allow(dev, time_svc::nowUtc());
}
SensorEngine engine(sink, nullptr);
SensorConfig conf;
#if YM_PROTOTYPE
SimSource sim;
bool simOn = false;
SensorConfig savedConf;  // real settings while the simulation runs
#else
constexpr bool simOn = false;  // the simulation exists in prototype builds only
#endif
int32_t lastVoltUv[kVoltChannels] = {};
bool voltSeen[kVoltChannels] = {};

// Zero calibration in progress.
bool zeroActive = false;
uint32_t zeroCmdId = 0;
uint8_t zeroCount = 0;
int32_t zeroBuf[kCurrentChannels][cfg::kZeroSamples];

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

// In simulation nothing is saved: changes and calibrations last until the simulation ends (D62).
bool saveConfig(const SensorConfig& c) {
  if (simOn) return true;
  uint8_t b[SensorConfig::kPackedSize];
  c.pack(b);
  return storage::settings().setBlob(Key::SensorCfg, b, sizeof(b));
}

void saveDay(bool clean) {
  uint8_t b[ysum::DayAccumulator::kStateSize];
  engine.day().save(b, clean);
  storage::settings().setBlob(Key::SumToday, b, sizeof(b));
}

// ---- hardware ----

void searchTemps() {
  uint8_t found[kMaxTemps][8];
  size_t n = ow.search(found, kMaxTemps);
  for (size_t i = 0; i < n; ++i) {
    bool known = false;
    for (uint8_t k = 0; k < romCount; ++k) known |= memcmp(roms[k], found[i], 8) == 0;
    if (!known && romCount < kMaxTemps) memcpy(roms[romCount++], found[i], 8);
  }
}

void probeAll(bool first) {
  engine.presence(SRC_DEV_ADS_V, adsV.probe(), nowMs());
  engine.presence(SRC_DEV_ADS_I, adsI.probe(), nowMs());
  if (engine.presenceOf(SRC_DEV_INA) != Presence::Present) engine.presence(SRC_DEV_INA, ina.begin(), nowMs());
  if (sht.kind() == ShtKind::None) sht.detect();
  engine.presence(SRC_DEV_SHT, sht.kind() != ShtKind::None, nowMs());
  if (romCount == 0) {
    searchTemps();
    for (uint8_t i = 0; i < romCount; ++i) engine.presence(SRC_TEMP + i, true, nowMs());
    if (romCount == 0) engine.presence(SRC_TEMP, false, nowMs());
  }
  if (first) {
    Serial.printf("[sensors] ADS1115 #1 (0x48, voltages): %s | ADS1115 #2 (0x49, current): %s\n",
                  engine.presenceOf(SRC_DEV_ADS_V) == Presence::Present ? "found" : "missing",
                  engine.presenceOf(SRC_DEV_ADS_I) == Presence::Present ? "found" : "missing");
    Serial.printf("[sensors] INA226 (0x40, V1 0-36 V): %s\n",
                  engine.presenceOf(SRC_DEV_INA) == Presence::Present ? "found" : "missing");
    Serial.printf("[sensors] DS18B20: %u found | humidity: %s\n", romCount,
                  sht.kind() == ShtKind::Sht3x ? "SHT3x" : sht.kind() == ShtKind::Sht4x ? "SHT4x" : "none");
  }
}

// Channel 1: ADS1115 #2 (A0) if present, else the built-in ADC; channel 2 only with the ADS1115 (D66).
void readCurrents(uint64_t now) {
  bool ads = engine.presenceOf(SRC_DEV_ADS_I) == Presence::Present;
  curSrc[0] = ads ? CurrentSource::Ads : internalAdcOk ? CurrentSource::InternalAdc : CurrentSource::None;
  curSrc[1] = ads && conf.currentChannels > 1 ? CurrentSource::Ads : CurrentSource::None;
  engine.setCurrentInternal(0, curSrc[0] == CurrentSource::InternalAdc);
  if (curSrc[0] == CurrentSource::None) return;
  sensorPower(true);
  if (pins::kSensorPower >= 0) vTaskDelay(pdMS_TO_TICKS(cfg::kSensorSettleMs));
  if (ads) {
    bool ok = true;
    for (uint8_t ch = 0; ch < conf.currentChannels && ch < kCurrentChannels && ok; ++ch) {
      int32_t uv;
      ok = adsI.readUv(ch, AdsPga::Fsr2048, AdsRate::Sps860, uv);
      if (ok) {
        nodeUv[ch] = uv;
        engine.current(ch, uv, now);
      }
    }
    engine.presence(SRC_DEV_ADS_I, ok, nowMs());
  } else {
    int32_t uv;
    if (internal_adc::readUv(cfg::kInternalAdcSamples, uv)) {
      nodeUv[0] = uv;
      engine.current(0, uv, now);
    }
  }
  sensorPower(false);
}

// V1: INA226 if found (and the system is not 48 V: its bus input ends at 36 V), else the divider.
void readVoltages(uint64_t now) {
  bool useIna = engine.presenceOf(SRC_DEV_INA) == Presence::Present && conf.nominalV != 48;
  bool adsOk = engine.presenceOf(SRC_DEV_ADS_V) == Presence::Present;
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch)
    voltSrc[ch] = !conf.voltOn(ch) ? VoltSource::None
                  : ch == 0 && useIna ? VoltSource::Ina226
                  : adsOk ? VoltSource::AdsDivider : VoltSource::None;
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
  for (uint8_t ch = useIna ? 1 : 0; ch < kVoltChannels && ok; ++ch) {
    if (!conf.voltOn(ch)) continue;
    int64_t sum = 0;
    for (uint8_t i = 0; i < cfg::kVoltageAverage && ok; ++i) {
      int32_t uv;
      ok = adsV.readUv(ch, AdsPga::Fsr4096, AdsRate::Sps860, uv);
      sum += uv;
    }
    if (!ok) break;
    int32_t adc = (int32_t)(sum / cfg::kVoltageAverage);
    lastVoltUv[ch] = adc * kVoltageDivider;  // terminal voltage before calibration
    voltSeen[ch] = true;
    engine.voltage(ch, adc, now);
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
  Serial.printf("[current] node %.4f V | I %s | zero %.4f V | %s%s\n", nodeUv[0] / 1e6,
                r.valid ? (String(r.value / 1000.0, 2) + " A").c_str() : "-- (no sensor signal: node outside 0.5..2.0 V)", conf.zeroUv[0] / 1e6,
                curSrc[0] == CurrentSource::Ads ? "ADS1115 #2 A0" : "built-in ADC GPIO 1",
                engine.pump(0).running ? " | pump RUNNING" : "");
}

void temps(uint64_t now, bool startNow) {
  if (convPending && now >= convAtMs) {
    convPending = false;
    for (uint8_t i = 0; i < romCount; ++i) {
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
    for (uint8_t i = 0; i < romCount; ++i) engine.presence(SRC_TEMP + i, false, nowMs());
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
  if (on && !simOn) savedConf = conf;
  if (!on && simOn) {
    conf = savedConf;  // settings changed during the simulation are dropped
    engine.configure(conf);
  }
  simOn = on;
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

void finishZero() {
  zeroActive = false;
  SensorConfig c = conf;
  int32_t z[kCurrentChannels] = {};
  for (uint8_t ch = 0; ch < kCurrentChannels; ++ch) {
    if (curSrc[ch] == CurrentSource::None) continue;
    if (!zeroFromSamples(zeroBuf[ch], cfg::kZeroSamples, z[ch])) {
      reply(zeroCmdId, "zero calibration refused: pump %u reads too far from 2.5 V (sensor missing or wired wrong?)",
            ch + 1);
      return;
    }
    c.zeroUv[ch] = z[ch];
  }
  if (!saveConfig(c)) {
    reply(zeroCmdId, "zero calibration failed: settings not saved");
    return;
  }
  conf = c;
  engine.configure(conf);
  for (uint8_t ch = 0; ch < kCurrentChannels; ++ch) {
    if (curSrc[ch] == CurrentSource::None) continue;
    engine.clearPump(ch);  // a "run" seen with the old zero was an offset, not the pump
    LogEventInput ev = LogEventInput::make(EV_CALIBRATED, SEV_INFO, SRC_CURRENT + ch).value(z[ch]).flag(simOn ? LF_SIM : 0);
    ev.data[4] = CAL_ZERO;
    log_task::post(ev);
  }
  for (uint8_t ch = 0; ch < kCurrentChannels; ++ch)
    if (curSrc[ch] != CurrentSource::None) Serial.printf("[sensors] pump %u zero %.4f V\n", ch + 1, z[ch] / 1e6);
  reply(zeroCmdId, "zero calibrated");
}

void zeroTick() {
  if (!zeroActive) return;
  for (uint8_t ch = 0; ch < conf.currentChannels && ch < kCurrentChannels; ++ch) {
    zeroBuf[ch][zeroCount] = engine.lastAdcUv(ch);
  }
  if (++zeroCount >= cfg::kZeroSamples) finishZero();
}

void handle(const Cmd& c, uint64_t now) {
  switch (c.type) {
    case CmdType::SetConfig: {
      const char* why = c.cfg.validate();
      if (why) {
        reply(c.id, "settings rejected: %s", why);
        break;
      }
      if (!saveConfig(c.cfg)) {
        reply(c.id, "settings could not be saved");
        break;
      }
      conf = c.cfg;
      engine.configure(conf);
      log_task::post(LogEventInput::make(EV_SETTINGS_CHANGED).value(SG_SENSORS));
      reply(c.id, simOn ? "sensor settings applied (simulation: not saved)" : "sensor settings saved");
      break;
    }
    case CmdType::Zero: {
      // The owner presses it with the pump off (D68). A wrong zero itself can look like a running pump,
      // so "running" is not a reason to refuse; the result must lie within 2.5 V +-0.1 V instead.
      if (curSrc[0] == CurrentSource::None) reply(c.id, "zero calibration refused: no current ADC (ADS1115 #2 or built-in)");
      else if (zeroActive) reply(c.id, "zero calibration already running");
      else {
        zeroActive = true;
        zeroCmdId = c.id;
        zeroCount = 0;
      }
      break;
    }
    case CmdType::VoltCal: {
      uint8_t ch = c.a;
      int32_t gain = 0;
      if (ch >= kVoltChannels || !conf.voltOn(ch) || !voltSeen[ch] || !engine.volt(ch).valid) {
        reply(c.id, "calibration refused: V%u has no reading", ch + 1);
      } else if (!gainFromReference(lastVoltUv[ch], c.v, conf.volt[ch].offsetMv, gain)) {
        reply(c.id, "calibration refused: reference %ld mV is more than 20%% away from the reading", (long)c.v);
      } else {
        SensorConfig n = conf;
        n.volt[ch].gainPpm = gain;
        if (!saveConfig(n)) {
          reply(c.id, "calibration failed: settings not saved");
          break;
        }
        conf = n;
        engine.configure(conf);
        LogEventInput ev = LogEventInput::make(EV_CALIBRATED, SEV_INFO, SRC_VOLT + ch).value(gain).flag(simOn ? LF_SIM : 0);
        ev.data[4] = CAL_GAIN;
        log_task::post(ev);
        reply(c.id, "V%u gain %.6f", ch + 1, gain / 1e6);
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
  memcpy(s.voltSource, voltSrc, sizeof(voltSrc));
  memcpy(s.currentSource, curSrc, sizeof(curSrc));
  memcpy(s.nodeUv, nodeUv, sizeof(nodeUv));
  s.temps = simOn ? 1 : romCount;
  for (uint8_t i = 0; i < kMaxTemps; ++i) {
    s.tempPresence[i] = engine.presenceOf(SRC_TEMP + i);
    s.temp[i] = engine.temp(i);
    s.alarm[kVoltChannels + i] = engine.alarmActive(SRC_TEMP + i);
  }
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch) {
    s.volt[ch] = engine.volt(ch);
    s.alarm[ch] = engine.alarmActive(SRC_VOLT + ch);
    s.noVolt[ch] = engine.noVoltage(ch);
  }
  uint64_t now = nowMs();
  for (uint8_t ch = 0; ch < kCurrentChannels; ++ch) {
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
  s.cfg = conf;
  xSemaphoreTake(mtx, portMAX_DELAY);
  snap = s;
  xSemaphoreGive(mtx);
}

}  // namespace

bool begin() {
  mtx = xSemaphoreCreateMutex();
  queue = xQueueCreate(cfg::kQueueSensCmd, sizeof(Cmd));
  if (!mtx || !queue) return false;
  uint8_t b[SensorConfig::kPackedSize + 1];
  size_t n = sizeof(b);
  if (storage::settings().getBlob(Key::SensorCfg, b, n) && !conf.unpack(b, n))
    Serial.println("WARNING: stored sensor settings unreadable; using defaults");
  engine.configure(conf);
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
void restoreRecorded() {
  uint64_t t0 = nowMs();
  uint32_t n = 0, before = 0;
  do {
    rtos::watchdogFeed();
    before = log_task::scanBack(before, cfg::kRestoreChunk, [](const LogRecord& r, void* p) {
      ++*static_cast<uint32_t*>(p);
      engine.restoreRecord(r.type, r.flags, r.source, (int32_t)getU32(r.data));
      return true;
    }, &n);
    vTaskDelay(1);
  } while (before);
  Serial.printf("[sensors] last recorded values: %lu log records read in %lu ms\n", (unsigned long)n,
                (unsigned long)(nowMs() - t0));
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
    }
    if (tenth) lastH = now;
    zeroTick();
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

bool request(CmdType t, String& out, uint8_t a, int32_t v, const SensorConfig* c, uint32_t timeoutMs) {
  static Cmd cmd;  // large: keep it off small stacks; callers are serialised by the queue send below
  static SemaphoreHandle_t reqMtx = xSemaphoreCreateMutex();
  xSemaphoreTake(reqMtx, portMAX_DELAY);
  cmd = Cmd();
  cmd.type = t;
  cmd.a = a;
  cmd.v = v;
  cmd.id = nextId++;
  if (c) cmd.cfg = *c;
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
               milli(s.volt[ch], 2, " V").c_str(), s.noVolt[ch] ? "  NO VOLTAGE" : s.alarm[ch] ? "  ALARM" : "");
  }
  for (uint8_t ch = 0; ch < s.cfg.currentChannels; ++ch)
    out.printf("[sensors]   pump %u  %s  %s%s\n", ch + 1, milli(s.amps[ch], 2, " A").c_str(),
               s.pumpRunning[ch] ? "RUNNING " : "stopped", s.pumpRunning[ch] ? (String(s.pumpRunS[ch]) + " s").c_str() : "");
  for (uint8_t i = 0; i < s.temps; ++i)
    out.printf("[sensors]   T%u %s%s\n", i + 1, milli(s.temp[i], 1, " C").c_str(), s.alarm[kVoltChannels + i] ? "  ALARM" : "");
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
