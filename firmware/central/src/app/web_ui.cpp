#include "web_ui.h"

#include <algorithm>

#include <WebServer.h>
#include <WiFi.h>

#include <vector>

#include "../app_config.h"
#include "../core/channel_snapshot.h"
#include "../core/cred_store.h"
#include "../core/web_guard.h"
#if YM_PROTOTYPE
#include "../core/sim_source.h"
#endif
#include "cloud.h"
#include "event_text.h"
#include "health.h"
#include "index_html.h"
#include "log_task.h"
#include "ota.h"
#include "rtos.h"
#include "sensors.h"
#include "time_svc.h"
#include "wifi_mgr.h"

using namespace ylog;
using namespace ysens;

namespace web_ui {
namespace {

WebServer server(80);
String deviceId;

// ---------- helpers ----------

String esc(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); ++i) {
    char c = in[i];
    if (c == '"' || c == '\\') { out += '\\'; out += c; }
    else if (c == '\n') out += "\\n";
    else if ((uint8_t)c >= 0x20) out += c;
  }
  return out;
}
String q(const String& s) { return "\"" + esc(s) + "\""; }
const char* b(bool v) { return v ? "true" : "false"; }

void sendJson(const String& j, int code = 200) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", j);
}
void sendText(int code, const String& t) { server.send(code, "text/plain", t); }

uint32_t argU32(const char* name, uint32_t def = 0) {
  return server.hasArg(name) ? (uint32_t)strtoul(server.arg(name).c_str(), nullptr, 10) : def;
}
long argLong(const char* name, long def = 0) {
  return server.hasArg(name) ? strtol(server.arg(name).c_str(), nullptr, 10) : def;
}

// Requests that change state come only from the unit's own page (D103, core/web_guard.h).
bool guardOk(bool reply) {
  String host = server.hostHeader(), origin = server.header("Origin"), page = server.header(yweb::kPageHeader);
  String local = server.client().localIP().toString();
  yweb::Guard g = yweb::check(host.c_str(), origin.c_str(), page.c_str(), local.c_str());
  if (g == yweb::Guard::Ok) return true;
  if (reply) {
    server.send(403, "text/plain", yweb::guardText(g));
    Serial.printf("[web] 403 %s: %s (Host '%.40s')\n", server.uri().c_str(), yweb::guardText(g), host.c_str());
  }
  return false;
}
WebServer::THandlerFunction guarded(WebServer::THandlerFunction f) {
  return [f]() {
    if (guardOk(true)) f();
  };
}
long argLong(const String& name, long def = 0) { return argLong(name.c_str(), def); }

const char* presName(Presence p) {
  switch (p) {
    case Presence::Present: return "ok";
    case Presence::Missing: return "missing";
    case Presence::Lost: return "lost";
    default: return "unknown";
  }
}

String reading(const Reading& r) { return r.valid ? String(r.value) : String("null"); }
String orNull(bool none, int32_t v) { return none ? String("null") : String(v); }

// ---------- status and sensors ----------

String dayJson(const ysum::DayRecord& d) {
  return "{\"day\":" + String(d.day) + ",\"flags\":" + String(d.flags) + ",\"pumpCount\":[" + String(d.pumpCount[0]) + "," +
         String(d.pumpCount[1]) + "],\"pumpSec\":[" + String(d.pumpSec[0]) + "," + String(d.pumpSec[1]) + "],\"vMin\":" +
         orNull(d.vMinMv == ysum::kNoMv, d.vMinMv) + ",\"vMax\":" + orNull(d.vMaxMv == ysum::kNoMv, d.vMaxMv) +
         ",\"rhAvg\":" + orNull(d.rhAvg == ysum::kNoRh, d.rhAvg) + ",\"rhMax\":" + orNull(d.rhMax == ysum::kNoRh, d.rhMax) +
         ",\"tMin\":" + orNull(d.tMin == ysum::kNoTemp, d.tMin) + ",\"tMax\":" + orNull(d.tMax == ysum::kNoTemp, d.tMax) +
         ",\"waterCount\":" + String(d.waterCount) + ",\"waterSec\":" + String(d.waterSec) + "}";
}

// Labels of the voltage / current slots (D108).
const char* const kVoltLabel[kVoltSlots] = {"V1", "V2", "V3", "V4", "ina1.v", "ina2.v", "ina3.v", "ina4.v", "div1.v"};
String curLabel(uint8_t slot, const SensorConfig& c) {
  if (slot < 2) return "Pump " + String(slot + 1);
  CurId k = curOfSlot(slot, c);
  return k == kCurIds ? "" : chanName(chanOfCur(k));
}
ChanId curChan(CurId k) { return chanOfCur(k); }

String voltSourceJson(VoltSource v, uint8_t slot) {
  switch (v) {
    case VoltSource::Ina226: {
      uint8_t n = slot > kVsInaFirst && slot < kVsDiv1 ? slot - kVsInaFirst + 1 : 1;
      return String("{\"name\":\"INA226 #") + n + " (0x4" + String(n - 1) + ")\",\"limitMv\":" + String(kInaLimitMv) + "}";
    }
    case VoltSource::AdsDivider: return "{\"name\":\"ADS1115 #1 + 21:1 divider\",\"limitMv\":" + String(kAdsDividerLimitMv) + "}";
    default: return "{\"name\":\"none\",\"limitMv\":0}";
  }
}

String currentSourceJson(CurrentSource c, const sensors::Snapshot& s, uint8_t slot) {
  switch (c) {
    case CurrentSource::Ina226Shunt: {
      uint8_t n = inaOfCur(curOfSlot(slot, s.cfg));
      if (!n) n = 1;
      uint32_t r = s.cc.inaCal(n, s.cfg).shuntUohm;
      return String("{\"name\":\"INA226 #") + n + " shunt (0x4" + String(n - 1) + "), " + String(r / 1000.0, r % 1000 ? 3 : 0) +
             " mOhm\",\"limitMa\":" + String(inaLimitMa(r)) + "}";
    }
    case CurrentSource::Ads:
      return String("{\"name\":\"ADS1115 #2 (0x49) ") + (slot == 1 ? "A1" : "A0") + "\",\"limitMa\":" + String(kCurrentLimitMa) + "}";
    case CurrentSource::InternalAdc: return "{\"name\":\"built-in ADC, GPIO 1\",\"limitMa\":" + String(kCurrentLimitMa) + "}";
    default: return "{\"name\":\"none\",\"limitMa\":0}";
  }
}

// Channels reported to the server (D108, D111), in description order: id, journal code, value, Priority.
String channelsJson(const sensors::Snapshot& s) {
  String j = "[";
  bool first = true;
  for (uint8_t i = 0; i < kChanCount; ++i) {
    if (!s.listed[i]) continue;
    ChanId id = (ChanId)i;
    char t = chanType(id);
    if (!first) j += ",";
    first = false;
    j += "{\"id\":" + q(chanName(id)) + ",\"t\":\"" + String(t) + "\",\"src\":" + String(chanSrc(id, s.cfg, s.v1Ina)) +
         ",\"v\":" + reading(sensors::channelValue(s, id)) + ",\"prio\":" + b(s.cc.prioOn(id)) + ",\"ina\":" + b(chanIna(id)) + "}";
  }
  return j + "]";
}

String sensorsJson(const sensors::Snapshot& s) {
  String j = "{\"presence\":{\"adsVolt\":" + q(presName(s.adsVolt)) + ",\"adsCurrent\":" + q(presName(s.adsCurrent)) +
             ",\"ina\":" + q(presName(s.ina)) + ",\"ina2\":" + q(presName(s.ina2)) + ",\"ina3\":" + q(presName(s.inaN[2])) +
             ",\"ina4\":" + q(presName(s.inaN[3])) + ",\"sht\":" + q(presName(s.sht)) +
             ",\"temps\":" + String(s.temps) + "},";
  j += "\"sources\":{\"volt\":[";
  for (uint8_t ch = 0; ch < kVoltSlots; ++ch) {
    String src = voltSourceJson(s.voltSource[ch], ch);
    j += String(ch ? "," : "") + src.substring(0, src.length() - 1) + ",\"label\":\"" + kVoltLabel[ch] + "\",\"mv\":" +
         reading(s.volt[ch]) + "}";
  }
  j += "],\"current\":[";
  for (uint8_t ch = 0; ch < kCurrentSlots; ++ch) {
    String src = currentSourceJson(s.currentSource[ch], s, ch);
    j += String(ch ? "," : "") + src.substring(0, src.length() - 1) + ",\"label\":" + q(curLabel(ch, s.cfg)) +
         ",\"ma\":" + reading(s.amps[ch]) + ",\"sensor\":" + q(presName(s.currentPresence[ch])) + ",\"nodeUv\":" + String(s.nodeUv[ch]);
    if (s.currentSource[ch] == CurrentSource::Ina226Shunt)
      j += ",\"shuntNv\":" + String(s.shuntNv[ch]) + ",\"signedMa\":" + String(s.signedMa[ch]);
    j += "}";
  }
  j += "]},\"volt\":[";
  bool first = true;
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch) {
    if (!s.cfg.voltOn(ch)) continue;
    if (!first) j += ",";
    first = false;
    j += "{\"ch\":" + String(ch + 1) + ",\"name\":" + q(ch ? s.cfg.names[ch - 1] : "Pump supply") +
         ",\"mv\":" + reading(s.volt[ch]) + ",\"alarm\":" + b(s.voltAlarm[ch]) +
         ",\"noVolt\":" + b(s.noVolt[ch]) + "}";
  }
  j += "],\"pumps\":[";
  for (uint8_t ch = 0; ch < s.cfg.currentChannels; ++ch) {
    if (ch) j += ",";
    j += "{\"ch\":" + String(ch + 1) + ",\"ma\":" + reading(s.amps[ch]) + ",\"running\":" + b(s.pumpRunning[ch]) +
         ",\"runS\":" + String(s.pumpRunS[ch]) + ",\"peakMa\":" + String(s.pumpPeakMa[ch]) +
         ",\"sensor\":" + q(presName(s.currentPresence[ch])) + "}";
  }
  j += "],\"temps\":[";
  first = true;
  for (uint8_t i = 0; i < kMaxTemps; ++i) {
    if (!s.tempFitted[i]) continue;  // numbers are pinned to the ROM (D108): T2 may be there without T1
    if (!first) j += ",";
    first = false;
    j += "{\"n\":" + String(i + 1) + ",\"mc\":" + reading(s.temp[i]) + ",\"state\":" + q(presName(s.tempPresence[i])) +
         ",\"alarm\":" + b(s.tempAlarm[i]) + "}";
  }
  j += "],\"rh\":" + reading(s.rh) + ",\"enclosure\":" + reading(s.enclosure) + ",\"today\":" + dayJson(s.today);
  const WaterView& w = s.water;
  ysync::Status cs = cloud::status();
  j += ",\"channels\":" + channelsJson(s) + ",\"chServer\":" +
       q(!cs.channels ? "none" : cs.channelsV == 2 ? "v2" : "D108");
  j += ",\"water\":{\"fitted\":" + String(b(s.waterFitted)) + ",\"on\":" + b(s.cfg.waterOn) + ",\"measured\":" +
       b(w.measured) + ",\"state\":" +
       q(w.fault ? "fault" : w.state == WaterState::Wet ? "wet" : w.state == WaterState::Dry ? "dry" : "unknown") +
       ",\"rw\":" + (w.rwOhm == kWaterOpen ? String("null") : String(w.rwOhm)) + ",\"v1\":" + String(w.v1Uv) +
       ",\"v2\":" + String(w.v2Uv) + ",\"wetForS\":" + String(w.wetForS) + "}";
  j += "}";
  return j;
}

void handleStatus() {
  wifi_mgr::State ns = wifi_mgr::state();
  sensors::Snapshot s = sensors::snapshot();
  log_task::PageStats ls = log_task::pageStats();
  ylog::Stamp now = time_svc::stamp();
  time_svc::PageStatus ts = time_svc::pageStatus();
  String j = "{\"firmware\":\"" YM_FW_VERSION "\",\"deviceId\":" + q(deviceId) + ",\"uptime\":" + String(millis() / 1000) +
             ",\"heap\":" + String(ESP.getFreeHeap());
  j += ",\"wifi\":{\"connected\":" + String(b(ns.staConnected)) + ",\"ssid\":" + q(wifi_mgr::stationSsid()) +
       ",\"ip\":" + q(wifi_mgr::stationIp()) + ",\"rssi\":" + String(wifi_mgr::rssi()) + ",\"slot\":" +
       String(ns.staConnected ? (int)ns.slot : -1) + ",\"state\":" + q(ywifi::netStateName((ywifi::NetState)ns.netState)) + "}";
  j += ",\"ap\":{\"on\":" + String(b(ns.apActive)) + ",\"ssid\":" + q(ns.apSsid) + ",\"ip\":" +
       q(ns.apActive ? wifi_mgr::ipString(ns.apIp) : String("")) + ",\"clients\":" + String(ns.apClients) +
       ",\"secured\":" + b(ns.apSecured) + ",\"offIn\":" + String(ns.apSecondsToOff) + "}";
  j += ",\"time\":{\"utc\":" + String(now.utc) + ",\"trust\":" + String(now.trust) + ",\"rtc\":" + b(ts.st.rtcPresent) + "}";
  j += ",\"sensors\":" + sensorsJson(s);
  uint32_t maxs = ls.log.maxSegments ? ls.log.maxSegments : 1;
  j += ",\"log\":{\"available\":" + String(b(ls.available)) + ",\"fillPct\":" + String(ls.log.segments * 100 / maxs) +
       ",\"profile\":" + q(ls.profile ? "debug" : "work") + ",\"records\":" + String(ls.log.nextSeq) + "}";
  j += ",\"ota\":" + ota::statusJson() + "}";
  sendJson(j);
}

void handleSensors() { sendJson(sensorsJson(sensors::snapshot())); }

String configJson(const SensorConfig& c) {
  String j = "{\"voltEnabled\":" + String(c.voltEnabled) + ",\"nominalV\":" + String(c.nominalV) +
             ",\"currentChannels\":" + String(c.currentChannels) + ",\"volt\":[";
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch) {
    if (ch) j += ",";
    j += "{\"gain\":" + String(c.volt[ch].gainPpm) + ",\"offset\":" + String(c.volt[ch].offsetMv) + ",\"low\":" +
         String(c.volt[ch].lowMv) + ",\"high\":" + String(c.volt[ch].highMv) + ",\"name\":" +
         q(ch ? c.names[ch - 1] : "Pump supply") + "}";
  }
  j += "],\"zero\":[" + String(c.zeroUv[0]) + "," + String(c.zeroUv[1]) + "],\"pumpOnMa\":" + String(c.pumpOnMa) +
       ",\"pumpOffMa\":" + String(c.pumpOffMa) + ",\"pumpOnMaInt\":" + String(c.pumpOnMaInt) +
       ",\"pumpOffMaInt\":" + String(c.pumpOffMaInt) + ",\"waterOn\":" + String(c.waterOn) + ",\"waterPeriodS\":" +
       String(c.waterPeriodS) + ",\"waterWetOhm\":" + String(c.waterWetOhm) + ",\"waterDryOhm\":" + String(c.waterDryOhm) +
       ",\"waterOnDelayS\":" + String(c.waterOnDelayS) + ",\"waterOffDelayS\":" + String(c.waterOffDelayS) + ",\"pumpOnMs\":" + String(c.pumpOnMs) + ",\"pumpOffMs\":" +
       String(c.pumpOffMs) + ",\"pumpLongMin\":" + String(c.pumpLongMin) + ",\"tempLow\":" + String(c.tempLowC10) +
       ",\"tempHigh\":" + String(c.tempHighC10) + ",\"stepMv\":" + String(c.stepMv) + ",\"stepMc\":" + String(c.stepMc) +
       ",\"gapS\":" + String(c.gapS) + ",\"current1Src\":" + String(c.current1Src) + ",\"shuntUohm\":" +
       String(c.shuntUohm) + ",\"inaZero\":" + String(c.inaZeroNv) + ",\"inaGain\":" + String(c.inaGainPpm) +
       ",\"inaInvert\":" + String(c.inaInvert) + ",\"profile\":" + q(log_task::getProfile() ? "debug" : "work") + "}";
  return j;
}

// Channel settings (D108).
String channelConfigJson(const ChannelConfig& c) {
  String j = "{\"extra\":" + String(c.extra) + ",\"ina2\":{\"shunt\":" + String(c.ina2.shuntUohm) + ",\"zero\":" +
             String(c.ina2.zeroNv) + ",\"gain\":" + String(c.ina2.gainPpm) + ",\"inv\":" + String(c.ina2.invert) +
             "},\"xvolt\":[";
  for (uint8_t i = 0; i < kVoltExtra; ++i) {
    const VoltChannel& v = c.volt[i];
    j += String(i ? "," : "") + "{\"slot\":" + String(kVoltChannels + i) + ",\"label\":\"" + kVoltLabel[kVoltChannels + i] +
         "\",\"gain\":" + String(v.gainPpm) + ",\"offset\":" + String(v.offsetMv) + ",\"low\":" + String(v.lowMv) +
         ",\"high\":" + String(v.highMv) + "}";
  }
  j += "],\"pumps\":{";
  for (uint8_t k = 0; k < kCurIds; ++k) {
    const PumpCfg& p = c.pump[k];
    j += String(k ? "," : "") + q(chanName(curChan((CurId)k))) + ":{\"pump\":" + String(p.pump) + ",\"on\":" +
         String(p.onMa) + ",\"off\":" + String(p.offMa) + "}";
  }
  return j + "}}";
}

// ---------- Sensors page by device (D109) ----------

const char* devState(Presence p) {
  return p == Presence::Present ? "found" : p == Presence::Lost ? "lost" : p == Presence::Missing ? "not found" : "checking";
}
// Old summary / journal role of a channel: "Voltage 1".."Voltage 4", "Current 1" (main pump), "Current 2"; else "".
String reportedAs(uint32_t src) {
  if (src >= SRC_VOLT && src < SRC_VOLT + kVoltChannels) return "Voltage " + String(src - SRC_VOLT + 1);
  if (src == SRC_CURRENT) return "Current 1";
  if (src == SRC_CURRENT + 1) return "Current 2";
  return "";
}
String romHex(const uint8_t* r) {
  char b[24];
  snprintf(b, sizeof(b), "%02X-%02X%02X%02X%02X%02X%02X", r[0], r[6], r[5], r[4], r[3], r[2], r[1]);
  return b;
}
bool chanOn(const sensors::Snapshot& s, ChanId id) {
  const SensorConfig& c = s.cfg;
  const ChannelConfig& cc = s.cc;
  if (uint8_t n = chanInaN(id)) return chanType(id) == 'v' ? cc.inaVoltOn(n) : cc.inaCurrentOn(n, c);
  switch (id) {
    case CH_DIV1_V: return !s.v1Ina || (cc.extra & ChannelConfig::kDiv1);
    case CH_DIV2_V: case CH_DIV3_V: case CH_DIV4_V: return c.voltOn(id - CH_DIV1_V);
    case CH_CLAMP1_I: return cc.clamp1On(c);
    case CH_CLAMP2_I: return c.currentChannels > 1;
    case CH_W1: return c.waterOn;
    default: return true;
  }
}
// Can the owner switch it off: not V1 from the divider, not the main pump, not T / SHT31 (found = read).
bool chanCanOff(const sensors::Snapshot& s, ChanId id) {
  CurId k = chanCur(id);
  if (k != kCurIds) return k != mainCur(s.cfg);
  if (id == CH_DIV1_V) return s.v1Ina;
  return id < CH_T1 || id == CH_W1;
}
// found / not found / beyond sensor range / no signal / off / alarm / no voltage / waiting. "alarm" = out of its
// norm by the log edges (red exactly when the server's "chv.o" bit is 1, D111 section 12).
const char* chanState(const sensors::Snapshot& s, ChanId id, bool devFound, bool out) {
  char t = chanType(id);
  uint8_t slot = chanSlot(id, s.cfg, s.v1Ina);
  Presence p = t == 'i' ? s.currentPresence[slot] : Presence::Present;
  return channelState(chanOn(s, id), devFound, p == Presence::Missing || p == Presence::Lost, s.rangeOut[id],
                      sensors::channelValue(s, id).valid, out, t == 'v' && s.noVolt[slot]);
}

// Norm of a channel in milli of its value unit (V, A, degC, %RH), as "lo" / "hi" of "chd" v2.
void normOf(const sensors::Snapshot& s, ChanId id, int32_t& lo, int32_t& hi) {
  ysync::ChannelEntry e;
  describeChannel(id, s.cfg, s.cc, nullptr, s.v1Ina, false, e);
  lo = e.lo;
  hi = e.hi;
}

String wordsJson(const ChannelWords& w) {
  String j = "{\"b\":[";
  for (uint8_t i = 0; i + 1 < w.n; ++i) j += String(i ? "," : "") + String(w.b[i]);
  j += "],\"t\":[";
  for (uint8_t i = 0; i < w.n; ++i) j += String(i ? "," : "") + q(w.t[i]);
  return j + "]}";
}

String cardJson(const sensors::Snapshot& s, ChanId id, const ChannelLabels& lb, const EdgeSet& edges, bool devFound) {
  const SensorConfig& c = s.cfg;
  const ChannelConfig& cc = s.cc;
  char t = chanType(id);
  uint8_t slot = chanSlot(id, c, s.v1Ina);
  uint32_t src = chanSrc(id, c, s.v1Ina);
  uint32_t bit = chBit(id);
  bool prio = cc.prioOn(id), out = prio && edges.out(src);
  int32_t lo, hi;
  normOf(s, id, lo, hi);
  String j = "{\"id\":" + q(chanName(id)) + ",\"t\":\"" + String(t) + "\",\"src\":" + String(src) + ",\"as\":" +
             q(reportedAs(src)) + ",\"name\":" + q(lb.name[id]) + ",\"dname\":" + q(defaultName(id)) + ",\"v\":" +
             reading(sensors::channelValue(s, id)) + ",\"state\":\"" + chanState(s, id, devFound, out) + "\",\"on\":" +
             b(chanOn(s, id)) + ",\"canOff\":" + b(chanCanOff(s, id)) + ",\"listed\":" + b(s.listed[id]) + ",\"prio\":" +
             b(prio) + ",\"out\":" + b(out) + ",\"show\":" + b(!(cc.hide & bit)) + ",\"hasLo\":" + b(t != 'w' && (cc.hasLo & bit)) +
             ",\"hasHi\":" + b(t != 'w' && (cc.hasHi & bit)) + ",\"lo\":" + String(lo) + ",\"hi\":" + String(hi) + ",\"dec\":" +
             String(chanDecimals(id)) + ",\"words\":" + wordsJson(lb.words[id]);
  if (t == 'v') {
    const VoltChannel& v = cc.voltOf(slot, c);
    j += ",\"slot\":" + String(slot) + ",\"gain\":" + String(v.gainPpm) + ",\"offset\":" + String(v.offsetMv) + ",\"limitMv\":" +
         String(chanIna(id) ? kInaLimitMv : kAdsDividerLimitMv) + ",\"rawUv\":" + String(s.voltRawUv[slot]);
  } else if (t == 'i') {
    CurId k = chanCur(id);
    const PumpCfg& p = cc.pump[k];
    bool internal = s.currentSource[slot] == CurrentSource::InternalAdc;
    j += ",\"slot\":" + String(slot) + ",\"ina\":" + b(chanIna(id)) + ",\"main\":" + b(k == mainCur(c)) +
         ",\"onMa\":" + String(internal ? c.pumpOnMaInt : p.onMa) + ",\"offMa\":" +
         String(internal ? c.pumpOffMaInt : p.offMa) + ",\"onMs\":" + String(p.onMs) + ",\"offMs\":" + String(p.offMs) +
         ",\"internal\":" + b(internal) + ",\"running\":" + b(s.pumpRunning[slot]) + ",\"runS\":" + String(s.pumpRunS[slot]) +
         ",\"runsToday\":" + String(s.pumpRunsToday[slot]) + ",\"secToday\":" + String(s.pumpSecToday[slot]) +
         ",\"runsFromDay\":" + b(slot < 2);  // slots 0, 1: the day summary; others: since start (RAM)
    if (chanIna(id)) {
      InaCal k2 = cc.inaCal(chanInaN(id), c);
      j += ",\"shunt\":" + String(k2.shuntUohm) + ",\"inv\":" + b(k2.invert) + ",\"gain\":" + String(k2.gainPpm) +
           ",\"zero\":" + String(k2.zeroNv) + ",\"limitMa\":" + String(inaLimitMa(k2.shuntUohm)) + ",\"shuntNv\":" +
           String(s.shuntNv[slot]) + ",\"signedMa\":" + String(s.signedMa[slot]);
    } else {
      j += ",\"gain\":" + String(cc.clampGainPpm[k == CUR_CLAMP2 ? 1 : 0]) + ",\"zero\":" +
           String(c.zeroUv[k == CUR_CLAMP2 ? 1 : 0]) + ",\"limitMa\":" + String(kCurrentLimitMa) + ",\"nodeUv\":" +
           String(s.nodeUv[slot]) + ",\"input\":" +
           q(internal ? "built-in ADC, GPIO 1" : k == CUR_CLAMP2 ? "ADS1115 #2 A1" : "ADS1115 #2 A0");
    }
  } else if (id >= CH_T1 && id <= CH_T8) {
    uint8_t i = id - CH_T1;
    j += ",\"rom\":" + q(romHex(s.rom[i])) + ",\"own\":" + b(cc.tempOwn >> i & 1);
  }
  return j + "}";
}

String deviceJson(const char* dev, const char* title, const char* addr, const char* state, bool found, const String& cards) {
  return String("{\"dev\":\"") + dev + "\",\"title\":" + q(title) + ",\"addr\":\"" + addr + "\",\"state\":\"" + state +
         "\",\"found\":" + b(found) + ",\"ch\":[" + cards + "]}";
}

// The Sensors page (D109, D111): blocks by device, cards by channel, settings and live values together.
void handleCards() {
  static sensors::Snapshot s;  // t_web only (~1 KB)
  s = sensors::snapshot();
  static ChannelLabels labels;  // t_web only (~3.7 KB)
  sensors::channelLabels(labels);
  EdgeSet edges;
  uint32_t lh;
  log_task::edgeState(edges, lh);
  auto cards = [&](ChanId from, ChanId to, bool found, bool onlyFitted) {
    String o;
    for (uint8_t i = from; i <= to; ++i) {
      if (onlyFitted && !s.tempFitted[i - CH_T1]) continue;
      if (o.length()) o += ",";
      o += cardJson(s, (ChanId)i, labels, edges, found);
    }
    return o;
  };
  bool a1 = s.adsVolt == Presence::Present;
  bool internal = s.currentSource[0] == CurrentSource::InternalAdc;
  bool clamps = s.adsCurrent == Presence::Present || internal;
  bool sht = s.sht == Presence::Present;
  // Simple summary pump (D111): the first current channel with Priority; none = slot 0 shows no pump.
  ChanId mainId = chanOfCur(mainCur(s.cfg));
  String j = "{\"nominalV\":" + String(s.cfg.nominalV) + ",\"main\":" + q(chanName(mainId)) + ",\"mainPrio\":" +
             b(s.cc.prioOn(mainId)) + ",\"tempLow\":" + String(s.cfg.tempLowC10) + ",\"tempHigh\":" + String(s.cfg.tempHighC10) +
             ",\"devices\":[";
  static const char* const kTitle[kInaCount] = {"INA226 #1", "INA226 #2", "INA226 #3", "INA226 #4"};
  static const char* const kDev[kInaCount] = {"ina1", "ina2", "ina3", "ina4"};
  static const char* const kAddr[kInaCount] = {"0x40", "0x41", "0x42", "0x43"};
  for (uint8_t n = 1; n <= kInaCount; ++n) {
    bool f = s.inaN[n - 1] == Presence::Present;
    ChanId v = (ChanId)(CH_INA1_V + 2 * (n - 1));
    j += deviceJson(kDev[n - 1], kTitle[n - 1], kAddr[n - 1], devState(s.inaN[n - 1]), f, cards(v, (ChanId)(v + 1), f, false)) + ",";
  }
  j += deviceJson("clamps", "HSTS016L clamps", internal && s.adsCurrent != Presence::Present ? "built-in ADC" : "ADS1115 #2 0x49",
                  clamps ? "found" : devState(s.adsCurrent), clamps, cards(CH_CLAMP1_I, CH_CLAMP2_I, clamps, false)) + ",";
  j += deviceJson("ads1", "ADS1115 #1 · dividers", "0x48", devState(s.adsVolt), a1, cards(CH_DIV1_V, CH_DIV4_V, a1, false)) + ",";
  j += deviceJson("temps", "DS18B20 temperature", "1-Wire", s.temps ? "found" : "not found", s.temps > 0,
                  cards(CH_T1, CH_T8, true, true)) + ",";
  j += deviceJson("sht", "SHT31 temperature and humidity", "0x44", devState(s.sht), sht, cards(CH_SHT_T, CH_SHT_H, sht, false)) + ",";
  j += deviceJson("water", "Bilge water sensor", "", s.waterFitted ? "found" : "not found", s.waterFitted,
                  cards(CH_W1, CH_W1, s.waterFitted, false));
  sendJson(j + "]}");
}

void setBit(uint8_t& f, uint8_t m, bool on) { f = on ? (uint8_t)(f | m) : (uint8_t)(f & ~m); }
void setBit32(uint32_t& f, uint32_t m, bool on) { f = on ? f | m : f & ~m; }

ChanId chanByName(const String& n) {
  for (uint8_t i = 0; i < kChanCount; ++i)
    if (n == chanName((ChanId)i)) return (ChanId)i;
  return kChanCount;
}

// A bound of the normal range from the page, in milli of the value unit, into the channel's own field.
// False: out of the field's range.
bool putBound(ChanId id, bool high, long milli, const sensors::Snapshot& s, SensorConfig& c, ChannelConfig& cc) {
  char t = chanType(id);
  if (t == 'v') {
    if (milli < 0 || milli > 65535) return false;
    uint8_t slot = chanSlot(id, c, s.v1Ina);
    VoltChannel& v = slot < kVoltChannels ? c.volt[slot] : cc.volt[slot - kVoltChannels];
    (high ? v.highMv : v.lowMv) = (uint16_t)milli;
  } else if (t == 'i') {
    (high ? cc.cur[chanCur(id)].hiMa : cc.cur[chanCur(id)].loMa) = (int32_t)milli;  // checked by normProblem
  } else if (id >= CH_T1 && id <= CH_T8) {
    if (milli < -55000 || milli > 125000) return false;
    uint8_t i = id - CH_T1;
    int16_t c10 = (int16_t)((milli + (milli < 0 ? -50 : 50)) / 100);
    if (cc.tempOwn >> i & 1) (high ? cc.tHighC10[i] : cc.tLowC10[i]) = c10;
    else (high ? c.tempHighC10 : c.tempLowC10) = c10;
  } else if (id == CH_SHT_T) {
    if (milli < -40000 || milli > 125000) return false;
    (high ? cc.shtHighC10 : cc.shtLowC10) = (int16_t)((milli + (milli < 0 ? -50 : 50)) / 100);
  } else if (id == CH_SHT_H) {
    if (milli < 0 || milli > 100000) return false;
    (high ? cc.rhHigh : cc.rhLow) = (uint8_t)((milli + 500) / 1000);
  }
  return true;
}

// One card of the Sensors page (D109, D111): only the fields of that channel; absent fields stay as they are.
// Units: mV, mA, ms, micro-ohm, ppm; norms "lo" / "hi" in milli of the value unit with "hasLo" / "hasHi".
// "prio" (or "pump" on a current channel), "show", "name" (<= 32 bytes, "" = default), words "wn" with "wt0".."wt3"
// and "wb0".."wb2" (milli).
void handleChannelPost() {
  ChanId id = chanByName(server.arg("id"));
  if (id == kChanCount) { sendText(400, "Unknown channel."); return; }
  static sensors::Snapshot s;  // t_web only
  s = sensors::snapshot();
  SensorConfig c = s.cfg;
  ChannelConfig cc = s.cc;
  char t = chanType(id);
  uint32_t bit = chBit(id);
  if (server.hasArg("on") && id != CH_W1) {
    bool on = argLong("on") != 0;
    if (!on && !chanCanOff(s, id) && chanOn(s, id)) {
      sendText(400, chanCur(id) != kCurIds ? "Not saved: this is the simple summary pump; it is always read. Give another current channel Priority first."
                                            : "Not saved: this channel cannot be switched off.");
      return;
    }
    if (uint8_t n = chanInaN(id)) {
      if (t == 'v') cc.setInaVoltOn(n, on);
      else if (mainCur(c) != curOfIna(n)) cc.setInaCurrentOn(n, on);
    } else {
      switch (id) {
        case CH_CLAMP1_I: if (mainCur(c) != CUR_CLAMP1) setBit(cc.extra, ChannelConfig::kClamp1, on); break;
        case CH_CLAMP2_I: c.currentChannels = on ? 2 : 1; break;
        case CH_DIV1_V: if (s.v1Ina) setBit(cc.extra, ChannelConfig::kDiv1, on); break;
        case CH_DIV2_V: case CH_DIV3_V: case CH_DIV4_V: {
          uint8_t m = (uint8_t)(1u << (id - CH_DIV1_V));
          c.voltEnabled = on ? c.voltEnabled | m : c.voltEnabled & (uint8_t)~m;
          break;
        }
        default: break;
      }
    }
  }
  if (server.hasArg("prio")) setBit32(cc.prio, bit, argLong("prio") != 0);
  else if (t == 'i' && server.hasArg("pump")) setBit32(cc.prio, bit, argLong("pump") != 0);  // 3.5.x synonym
  if (server.hasArg("show")) setBit32(cc.hide, bit, argLong("show") == 0);
  if (id >= CH_T1 && id <= CH_T8 && server.hasArg("own")) {  // before the bounds: they go to the chosen fields
    uint8_t i = id - CH_T1;
    bool own = argLong("own") != 0;
    if (own && !(cc.tempOwn >> i & 1)) {  // own limits start from the common ones
      cc.tLowC10[i] = c.tempLowC10;
      cc.tHighC10[i] = c.tempHighC10;
    }
    cc.tempOwn = own ? cc.tempOwn | (uint8_t)(1u << i) : cc.tempOwn & (uint8_t)~(1u << i);
  }
  if (t != 'w') {
    if (server.hasArg("hasLo")) setBit32(cc.hasLo, bit, argLong("hasLo") != 0);
    if (server.hasArg("hasHi")) setBit32(cc.hasHi, bit, argLong("hasHi") != 0);
    for (int hiSide = 0; hiSide < 2; ++hiSide) {
      const char* a = hiSide ? "hi" : "lo";
      if (server.hasArg(a) && server.arg(a).length() && !putBound(id, hiSide, argLong(a), s, c, cc)) {
        sendText(400, String("Not saved: the ") + (hiSide ? "upper" : "lower") + " bound is outside what the sensor can read.");
        return;
      }
    }
  }
  if (t == 'v') {
    uint8_t slot = chanSlot(id, c, s.v1Ina);
    VoltChannel& v = slot < kVoltChannels ? c.volt[slot] : cc.volt[slot - kVoltChannels];
    if (server.hasArg("gain")) v.gainPpm = (int32_t)argLong("gain");
    if (server.hasArg("offset")) v.offsetMv = (int16_t)argLong("offset");
  } else if (t == 'i') {
    CurId k = chanCur(id);
    PumpCfg& p = cc.pump[k];
    bool internal = s.currentSource[chanSlot(id, c, s.v1Ina)] == CurrentSource::InternalAdc;
    if (server.hasArg("onMa")) (internal ? c.pumpOnMaInt : p.onMa) = (uint16_t)argLong("onMa");
    if (server.hasArg("offMa")) (internal ? c.pumpOffMaInt : p.offMa) = (uint16_t)argLong("offMa");
    if (server.hasArg("onMs")) p.onMs = (uint16_t)argLong("onMs");
    if (server.hasArg("offMs")) p.offMs = (uint16_t)argLong("offMs");
    if (uint8_t n = chanInaN(id)) {
      InaCal ik = cc.inaCal(n, c);
      if (server.hasArg("shunt")) ik.shuntUohm = argU32("shunt");
      if (server.hasArg("inv")) ik.invert = argLong("inv") ? 1 : 0;
      if (server.hasArg("gain")) ik.gainPpm = (int32_t)argLong("gain");
      cc.setInaCal(n, c, ik);
    } else if (server.hasArg("gain")) {
      cc.clampGainPpm[k == CUR_CLAMP2 ? 1 : 0] = (int32_t)argLong("gain");
    }
  }
  if (cc.prioOn(id) != s.cc.prioOn(id) && (id == CH_SHT_T || id == CH_SHT_H)) cc.pumpsFromPrio();
  // Name and words (D111): checked before anything is saved.
  static ChannelLabels lb;  // t_web only
  sensors::channelLabels(lb);
  bool labelArg = server.hasArg("name") || server.hasArg("wn");
  char name[kChanNameMax + 1];
  strlcpy(name, lb.name[id], sizeof(name));
  if (server.hasArg("name")) {
    String n = server.arg("name");
    n.trim();
    if (!utf8Ok(n.c_str(), 0, kChanNameMax)) { sendText(400, "Not saved: the name must be up to 32 bytes of text."); return; }
    strlcpy(name, n == defaultName(id) ? "" : n.c_str(), sizeof(name));  // the default name is not stored
  }
  ChannelWords w = lb.words[id];
  if (server.hasArg("wn")) {
    w = ChannelWords();
    long n = argLong("wn");
    if (n < 0 || n > kWordsMax) { sendText(400, "Not saved: up to 4 words."); return; }
    w.n = (uint8_t)n;
    for (uint8_t i = 0; i < w.n; ++i) {
      String x = server.arg(String("wt") + i);
      x.trim();
      if (x.length() > kWordLen) { sendText(400, "Not saved: a word is longer than 24 bytes."); return; }
      strlcpy(w.t[i], x.c_str(), sizeof(w.t[i]));
      if (i + 1 < w.n) w.b[i] = (int32_t)argLong(String("wb") + i);
    }
    if (const char* why = wordsProblem(w, t, chanDecimals(id))) { sendText(400, String("Not saved: words: ") + why + "."); return; }
  }
  if (const char* why = c.validate()) { sendText(400, String("Not saved: ") + why + "."); return; }
  if (const char* why = cc.validate(c)) { sendText(400, String("Not saved: ") + why + "."); return; }
  String r;
  if (!sensors::requestSettings(c, cc, r)) { sendText(503, "Not saved: " + r + "."); return; }
  if (!r.startsWith("saved")) { sendText(400, "Not saved: " + r.substring(r.indexOf(':') + 1) + "."); return; }
  if (labelArg && (strcmp(name, lb.name[id]) != 0 || !(w == lb.words[id]))) {
    String rn;
    if (!sensors::setChannelLabel(id, name, w, rn)) { sendText(503, "Settings saved, name not saved: " + rn); return; }
  }
  cloud::limitsChanged();  // the description changed: "chd" at once (D111 section 14)
  sendText(200, "Saved");
}

// Main pump (D109) is chosen automatically from 3.6.0: the first current channel with Priority (D111).
void handleMainPump() {
  sendText(410, "Gone: the simple summary pump is now the first current channel with Priority (3.6.0).");
}

void handleProbe() {
  String r;
  bool ok = sensors::request(sensors::CmdType::Probe, r, 0, 0, nullptr, 8000);
  if (ok) cloud::limitsChanged();
  sendText(ok ? 200 : 503, r);
}

void handleConfigGet() {
  sensors::Snapshot s = sensors::snapshot();
  String j = configJson(s.cfg);
  j.remove(j.length() - 1);
  sendJson(j + ",\"ch\":" + channelConfigJson(s.cc) + "}");
}

// Channels card (D108): optional channels, INA226 #2, extra voltage slots, pumps per current channel, local names.
// Absent fields stay as they are.
void handleChannelsPost() {
  sensors::Snapshot s = sensors::snapshot();
  ChannelConfig c = s.cc;
  if (server.hasArg("extra")) c.extra = (uint8_t)argLong("extra");
  if (server.hasArg("ina2_shunt")) c.ina2.shuntUohm = argU32("ina2_shunt");
  if (server.hasArg("ina2_inv")) c.ina2.invert = argLong("ina2_inv") ? 1 : 0;
  if (server.hasArg("ina2_gain")) c.ina2.gainPpm = (int32_t)argLong("ina2_gain");
  for (uint8_t i = 0; i < kVoltExtra; ++i) {
    String p = "x" + String(kVoltChannels + i) + "_";
    VoltChannel& v = c.volt[i];
    if (server.hasArg(p + "gain")) v.gainPpm = (int32_t)argLong(p + "gain");
    if (server.hasArg(p + "offset")) v.offsetMv = (int16_t)argLong(p + "offset");
    if (server.hasArg(p + "low")) v.lowMv = (uint16_t)argLong(p + "low");
    if (server.hasArg(p + "high")) v.highMv = (uint16_t)argLong(p + "high");
  }
  for (uint8_t k = 0; k < kCurIds; ++k) {
    String p = String("p_") + chanName(curChan((CurId)k)) + "_";
    PumpCfg& pc = c.pump[k];
    if (server.hasArg(p + "pump")) {  // = Priority of a current channel (D111)
      pc.pump = argLong(p + "pump") ? 1 : 0;
      c.prioFromPumps();
    }
    if (server.hasArg(p + "on")) pc.onMa = (uint16_t)argLong(p + "on");
    if (server.hasArg(p + "off")) pc.offMa = (uint16_t)argLong(p + "off");
  }
  if (const char* why = c.validate(s.cfg)) { sendText(400, String("Not saved: ") + why + "."); return; }
  static ChannelNames names;  // t_web only
  sensors::channelNames(names);
  bool nameArgs = false;
  for (uint8_t i = 0; i < kChanCount; ++i) {
    String a = String("n_") + chanName((ChanId)i);
    if (!server.hasArg(a)) continue;
    String n = server.arg(a);
    n.trim();
    if (n.length() > kNameLen) { sendText(400, String("Name of ") + chanName((ChanId)i) + " is longer than 20 bytes."); return; }
    if (strcmp(names.of((ChanId)i), n.c_str()) != 0) nameArgs = true;
    names.set((ChanId)i, n.c_str());
  }
  String r, rn;
  if (nameArgs && !sensors::setChannelNames(names, rn)) { sendText(503, "Names not saved: " + rn); return; }
  bool ok = sensors::requestChannels(c, r);
  if (ok && r.startsWith("channel settings")) {
    cloud::limitsChanged();  // description changed: heartbeat "chd" at once
    sendText(200, r + (nameArgs ? "; names saved" : ""));
  } else {
    sendText(ok ? 400 : 503, r);
  }
}

// Form fields override the current settings; absent fields stay as they are.
void handleConfigPost() {
  SensorConfig c = sensors::snapshot().cfg;
  if (server.hasArg("nominalV")) {
    uint8_t v = (uint8_t)argLong("nominalV");
    if (v != c.nominalV) c.applyNominal(v);  // new system voltage: thresholds follow
  }
  if (server.hasArg("voltEnabled")) c.voltEnabled = (uint8_t)(argLong("voltEnabled") | 1);
  if (server.hasArg("currentChannels")) c.currentChannels = (uint8_t)argLong("currentChannels");
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch) {
    String p = "v" + String(ch + 1) + "_";
    if (server.hasArg(p + "gain")) c.volt[ch].gainPpm = (int32_t)argLong(p + "gain");
    if (server.hasArg(p + "offset")) c.volt[ch].offsetMv = (int16_t)argLong(p + "offset");
    if (server.hasArg(p + "low")) c.volt[ch].lowMv = (uint16_t)argLong(p + "low");
    if (server.hasArg(p + "high")) c.volt[ch].highMv = (uint16_t)argLong(p + "high");
    if (ch && server.hasArg(p + "name")) {
      String n = server.arg(p + "name");
      n.trim();
      if (n.length() > kNameLen) { sendText(400, "Name of V" + String(ch + 1) + " is longer than 20 bytes."); return; }
      strlcpy(c.names[ch - 1], n.c_str(), sizeof(c.names[0]));
    }
  }
  if (server.hasArg("pumpOnMa")) c.pumpOnMa = (uint16_t)argLong("pumpOnMa");
  if (server.hasArg("pumpOffMa")) c.pumpOffMa = (uint16_t)argLong("pumpOffMa");
  if (server.hasArg("waterOn")) c.waterOn = argLong("waterOn") ? 1 : 0;
  if (server.hasArg("waterPeriodS")) c.waterPeriodS = (uint8_t)argLong("waterPeriodS");
  if (server.hasArg("waterWetOhm")) c.waterWetOhm = (uint32_t)argLong("waterWetOhm");
  if (server.hasArg("waterDryOhm")) c.waterDryOhm = (uint32_t)argLong("waterDryOhm");
  if (server.hasArg("waterOnDelayS")) c.waterOnDelayS = (uint16_t)argLong("waterOnDelayS");
  if (server.hasArg("waterOffDelayS")) c.waterOffDelayS = (uint16_t)argLong("waterOffDelayS");
  if (server.hasArg("pumpOnMaInt")) c.pumpOnMaInt = (uint16_t)argLong("pumpOnMaInt");
  if (server.hasArg("pumpOffMaInt")) c.pumpOffMaInt = (uint16_t)argLong("pumpOffMaInt");
  if (server.hasArg("pumpOnMs")) c.pumpOnMs = (uint16_t)argLong("pumpOnMs");
  if (server.hasArg("pumpOffMs")) c.pumpOffMs = (uint16_t)argLong("pumpOffMs");
  if (server.hasArg("pumpLongMin")) c.pumpLongMin = (uint16_t)argLong("pumpLongMin");
  if (server.hasArg("tempLow")) c.tempLowC10 = (int16_t)argLong("tempLow");
  if (server.hasArg("tempHigh")) c.tempHighC10 = (int16_t)argLong("tempHigh");
  if (server.hasArg("stepMv")) c.stepMv = (uint16_t)argLong("stepMv");
  if (server.hasArg("stepMc")) c.stepMc = (uint16_t)argLong("stepMc");
  if (server.hasArg("gapS")) c.gapS = (uint16_t)argLong("gapS");
  if (server.hasArg("current1Src")) c.current1Src = (uint8_t)argLong("current1Src");
  if (server.hasArg("shuntUohm")) c.shuntUohm = (uint32_t)argLong("shuntUohm");
  if (server.hasArg("inaInvert")) c.inaInvert = argLong("inaInvert") ? 1 : 0;
  if (server.hasArg("inaGain")) c.inaGainPpm = (int32_t)argLong("inaGain");
  if (const char* why = c.validate()) { sendText(400, String("Not saved: ") + why + "."); return; }
  String r;
  bool ok = sensors::request(sensors::CmdType::SetConfig, r, 0, 0, &c);
  if (ok) cloud::limitsChanged();
  sendText(ok ? 200 : 503, r);
}

// Zero of all current channels being read, or of one (src = its journal source, D109).
void handleZero() {
  long src = argLong("src");
  if (src && (src < (long)SRC_CURRENT || src >= (long)(SRC_CURRENT + kCurrentSlots))) { sendText(400, "Unknown current channel."); return; }
  String r;
  bool ok = sensors::request(sensors::CmdType::Zero, r, src ? (uint8_t)(src - SRC_CURRENT + 1) : 0);
  sendText(ok && r.startsWith("zero calibrated") ? 200 : 409, r);
}

void handleRenumber() {
  String r;
  bool ok = sensors::request(sensors::CmdType::RenumberTemps, r);
  if (ok) cloud::limitsChanged();
  sendText(ok && r.startsWith("temperature") ? 200 : 409, r);
}

// Gain from a multimeter. Current: ref_ma, src = journal source of an INA226 current channel (default 33, pump 1,
// D106). Voltage: ref_mv and ch 1-4 (V1..V4) or src 17-25 (any voltage slot, D108).
void handleCalibrate() {
  long src = argLong("src");
  if (server.hasArg("ref_ma")) {
    long ma = argLong("ref_ma");
    if (!src) src = SRC_CURRENT;
    if (ma <= 0) { sendText(400, "A measured current in mA is required."); return; }
    if (src < (long)SRC_CURRENT || src >= (long)(SRC_CURRENT + kCurrentSlots)) { sendText(400, "Unknown current channel."); return; }
    String r;
    bool ok = sensors::request(sensors::CmdType::CurrentCal, r, (uint8_t)(src - SRC_CURRENT), ma);
    sendText(ok && r.indexOf("gain") > 0 ? 200 : 409, r);
    return;
  }
  long ch = src ? src - (long)SRC_VOLT + 1 : argLong("ch"), mv = argLong("ref_mv");
  if (ch < 1 || ch > kVoltSlots || mv <= 0) { sendText(400, "A voltage channel and a reference voltage in mV are required."); return; }
  String r;
  bool ok = sensors::request(sensors::CmdType::VoltCal, r, (uint8_t)(ch - 1), mv);
  sendText(ok && r.indexOf("gain") > 0 ? 200 : 409, r);
}

// ---------- log, CSV, summary ----------

bool inWindow(const RecordTime& t, uint32_t from, uint32_t to) {
  if (!t.utc) return from == 0;  // unknown time only without a date filter
  return t.utc >= from && (to == 0 || t.utc <= to);
}

struct LogQuery {
  uint32_t from, to;
  size_t limit, matched;
  uint32_t resume;  // seq to start from next time
  bool more;
  String out;
};

void handleLog() {
  LogQuery lq{argU32("from"), argU32("to"), (size_t)argU32("limit", 200), 0, 0, false, String()};
  if (lq.limit == 0 || lq.limit > 500) lq.limit = 500;
  uint32_t seq = argU32("after") + 1;
  while (seq && !lq.more) {
    rtos::watchdogFeed();
    seq = log_task::scan(seq, 256, [](const LogRecord& r, const RecordTime& t, void* p) {
      LogQuery& q = *static_cast<LogQuery*>(p);
      if (!inWindow(t, q.from, q.to)) return true;
      if (q.matched >= q.limit) {
        q.more = true;
        return false;
      }
      if (q.matched++) q.out += ",";
      q.resume = r.seq;
      q.out += "{\"seq\":" + String(r.seq) + ",\"t\":" + String(t.utc) + ",\"restored\":" + b(t.restored) +
               ",\"trust\":" + String(t.trust) + ",\"boot\":" + String(r.bootId) + ",\"up\":" + String(r.uptimeS) +
               ",\"type\":" + String(r.type) + ",\"sev\":" + String(r.severity) + ",\"src\":" + String(r.source) +
               ",\"flags\":" + String(r.flags) + ",\"text\":" + web_ui::q(eventText(r.type, r.severity, r.source, r.data, r.flags)) + "}";
      return true;
    }, &lq);
  }
  sendJson("{\"items\":[" + lq.out + "],\"next\":" + String(lq.resume) + ",\"more\":" + b(lq.more) + "}");
}

struct CsvCtx {
  uint32_t from, to;
  String buf;
};

void handleCsv() {
  CsvCtx c{argU32("from"), argU32("to"), String()};
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.sendHeader("Content-Disposition", "attachment; filename=\"yacht-monitor-" + deviceId + ".csv\"");
  server.send(200, "text/csv", "");
  server.sendContent("seq,time_utc,time_restored,trust,boot,uptime_s,type,severity,source,value,flags,text\r\n");
  uint32_t seq = 1;
  while (seq) {
    rtos::watchdogFeed();
    c.buf = "";
    seq = log_task::scan(seq, 128, [](const LogRecord& r, const RecordTime& t, void* p) {
      CsvCtx& c = *static_cast<CsvCtx*>(p);
      if (!inWindow(t, c.from, c.to)) return true;
      String text = eventText(r.type, r.severity, r.source, r.data, r.flags);
      text.replace("\"", "\"\"");
      bool meas = r.type == EV_VALUE || r.type == EV_DEBUG_VALUE || r.type == EV_ALARM_RAISED ||
                  r.type == EV_ALARM_CLEARED || r.type == EV_SENSOR_RANGE || r.type == EV_PUMP_ON ||
                  r.type == EV_NO_VOLTAGE || r.type == EV_VOLTAGE_BACK;
      int32_t v = (int32_t)getU32(r.data);
      c.buf += String(r.seq) + "," + (t.utc ? time_svc::iso(t.utc) : String("")) + "," + (t.restored ? "1" : "0") + "," +
               String(t.trust) + "," + String(r.bootId) + "," + String(r.uptimeS) + "," + String(r.type) + "," +
               String(r.severity) + "," + sourceName(r.source) + "," + (meas ? String(v / 1000.0, 3) : String(v)) + "," +
               String(r.flags) + ",\"" + text + "\"\r\n";
      return true;
    }, &c);
    if (c.buf.length()) server.sendContent(c.buf);
  }
  server.sendContent("");
}

void handleSummary() {
  std::vector<ysum::DayRecord> v;
  log_task::readSummaries(v);
  String j = "{\"today\":" + dayJson(sensors::snapshot().today) + ",\"days\":[";
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) j += ",";
    j += dayJson(v[i]);
  }
  sendJson(j + "]}");
}

void handleLogStats() {
  log_task::PageStats p = log_task::pageStats();
  sendJson("{\"available\":" + String(b(p.available)) + ",\"epoch\":" + q(String(p.log.epoch, HEX)) + ",\"segments\":" +
           String(p.log.segments) + ",\"maxSegments\":" + String(p.log.maxSegments) + ",\"logPct\":" + String(p.log.logPct) +
           ",\"nextSeq\":" + String(p.log.nextSeq) + ",\"unsent\":" + String(p.log.unsent) + ",\"overwrittenUnsent\":" +
           String(p.log.overwrittenUnsent) + ",\"writeErrors\":" + String(p.log.writeErrors) + ",\"capacity\":" +
           String(p.capacityBytes) + ",\"bytes24h\":" + String(p.bytes24h) + ",\"fullDay\":" + b(p.fullDay) +
           ",\"bytesSinceBoot\":" + String(p.bytesSinceBoot) + ",\"profile\":" + q(p.profile ? "debug" : "work") +
           ",\"summaries\":" + String(p.summaries) + "}");
}

void handleLogSettings() {
  if (server.hasArg("profile")) {
    String p = server.arg("profile");
    if ((p != "work" && p != "debug") || !log_task::setProfile(p == "work" ? PROFILE_WORK : PROFILE_DEBUG)) {
      sendText(400, "Profile must be work or debug.");
      return;
    }
  }
  if (server.hasArg("logPct")) {
    long pct = argLong("logPct");
    if (pct < kLogPctMin || pct > kLogPctMax || !log_task::setLogPct((uint8_t)pct)) {
      sendText(400, "Log size must be 20-80 % of the file system.");
      return;
    }
  }
  sendText(200, "Log settings saved.");
}

void handleLogClear() {
  if (server.arg("confirm") != "CLEAR") { sendText(400, "Type CLEAR to confirm."); return; }
  bool ok = log_task::clearLog();
  if (!ok) { sendText(500, "Log could not be cleared."); return; }
  String r;
  sensors::request(sensors::CmdType::LogCleared, r);  // values are written again as first ones (D100)
  cloud::requestHeartbeat();                           // the new epoch reaches the server soon
  sendText(200, "Journal cleared: a new epoch started. Settings, networks and the server binding are unchanged.");
}

// ---------- Wi-Fi and access point ----------

wifi_mgr::SavedView savedBuf[ywifi::kSlots];  // t_web only

void handleWifiGet() {
  size_t n = wifi_mgr::savedList(savedBuf, ywifi::kSlots);
  wifi_mgr::State s = wifi_mgr::state();
  String j = "{\"networks\":[";
  for (size_t i = 0; i < n; ++i) {
    const wifi_mgr::SavedView& v = savedBuf[i];
    if (i) j += ",";
    j += "{\"slot\":" + String(v.slot) + ",\"ssid\":" + q(v.ssid) + ",\"priority\":" + String(v.priority) +
         ",\"password\":" + b(v.hasPassword) + ",\"lastRssi\":" + String(v.lastRssi) + ",\"lastOk\":" + String(v.lastOkUtc) +
         ",\"lastGood\":" + b(v.lastGood) + ",\"connected\":" + b(s.staConnected && s.slot == v.slot) + "}";
  }
  sendJson(j + "],\"max\":" + String(ywifi::kSlots) + "}");
}

void handleScan() {
  static ywifi::ScanNet r[24];
  size_t n = wifi_mgr::scan(r, 24, cfg::kScanWaitMs);
  String j = "[";
  for (size_t i = 0; i < n; ++i) {
    if (i) j += ",";
    j += "{\"ssid\":" + q(r[i].ssid) + ",\"rssi\":" + String(r[i].rssi) + ",\"channel\":" + String(r[i].channel) + "}";
  }
  sendJson(j + "]");
}

bool postNet(NetCmd& c) {
  bool ok = wifi_mgr::post(c);
  ycred::CredStore::wipe(c.pass, sizeof(c.pass));
  return ok;
}

void handleWifiAdd() {
  String ssid = server.arg("ssid");
  ssid.trim();
  long prio = argLong("priority", ywifi::kDefaultPriority);
  NetCmd c = {};
  {
    String pass = server.arg("password");
    if (!ywifi::validSsid(ssid.c_str())) { sendText(400, "Network name must be 1-32 bytes."); return; }
    if (!ywifi::validPassword(pass.c_str())) { sendText(400, "Password must be empty (open network) or 8-63 characters."); return; }
    if (prio < 0 || prio > 255) { sendText(400, "Priority must be 0-255 (0 = highest)."); return; }
    strlcpy(c.pass, pass.c_str(), sizeof(c.pass));
  }
  c.type = NetCmdType::Add;
  c.arg = (uint8_t)prio;
  strlcpy(c.ssid, ssid.c_str(), sizeof(c.ssid));
  if (!postNet(c)) { sendText(503, "Busy, try again."); return; }
  for (int i = 0; i < 20; ++i) {  // t_net saves it within a few ms; confirm from storage
    delay(50);
    size_t n = wifi_mgr::savedList(savedBuf, ywifi::kSlots);
    for (size_t k = 0; k < n; ++k)
      if (ssid == savedBuf[k].ssid && savedBuf[k].priority == prio) {
        sendText(200, "Saved \"" + ssid + "\" in slot " + String(savedBuf[k].slot) + ".");
        return;
      }
  }
  sendText(409, "Not saved: all 20 slots may be in use.");
}

void handleWifiSlotCmd(NetCmdType t, const char* okText) {
  long slot = argLong("slot", -1);
  if (t != NetCmdType::ConnectSlot && (slot < 0 || slot >= ywifi::kSlots)) { sendText(400, "Slot 0-19 is required."); return; }
  NetCmd c = {};
  c.type = t;
  c.arg = slot < 0 ? 255 : (uint8_t)slot;
  if (t == NetCmdType::Priority) {
    long p = argLong("priority", -1);
    if (p < 0 || p > 255) { sendText(400, "Priority must be 0-255."); return; }
    c.arg2 = (uint8_t)p;
  }
  bool ok = postNet(c);
  sendText(ok ? 200 : 503, ok ? okText : "Busy, try again.");
}

// Wait briefly for t_net to apply an AP change so the reply reflects it.
bool waitAp(bool wanted) {
  for (int i = 0; i < 30; ++i) {
    if (wifi_mgr::state().apActive == wanted) return true;
    rtos::watchdogFeed();
    delay(100);
  }
  return false;
}

void handleAp() {
  bool on = argLong("on") != 0;
  if (!on && !wifi_mgr::state().staConnected) {
    sendText(409, "The access point stays on while no Wi-Fi network is connected.");
    return;
  }
  NetCmd c = {};
  c.type = on ? NetCmdType::ApStart : NetCmdType::ApStop;
  bool ok = wifi_mgr::post(c) && waitAp(on);
  wifi_mgr::State s = wifi_mgr::state();
  sendText(ok ? 200 : 500, !ok ? String("Could not change the access point.")
                               : on ? "Access point " + String(s.apSsid) + " is on at http://" + wifi_mgr::ipString(s.apIp)
                                    : String("Access point is off."));
}

void handleApPassword() {
  NetCmd c = {};
  bool empty;
  {
    String p = server.arg("password");
    if (p.length() && !ycred::CredStore::validApPassword(p.c_str())) {
      sendText(400, "Password must be 8-63 printable ASCII characters, or empty for an open network.");
      return;
    }
    empty = p.length() == 0;
    strlcpy(c.pass, p.c_str(), sizeof(c.pass));
  }
  c.type = NetCmdType::ApPassword;
  bool ok = postNet(c);
  sendText(ok ? 200 : 503, !ok ? String("Busy, try again.")
                               : empty ? String("The access point is open (no password).")
                                       : String("Access point password set (WPA2). Reconnect with the new password."));
}

// ---------- time ----------

void handleTimeGet() {
  time_svc::PageStatus p = time_svc::pageStatus();
  ylog::Stamp s = time_svc::stamp();
  sendJson("{\"utc\":" + String(s.utc) + ",\"trust\":" + String(s.trust) + ",\"rtcPresent\":" + b(p.st.rtcPresent) +
           ",\"rtcOsf\":" + b(p.st.rtcOsf) + ",\"rtcUtc\":" + String(p.st.rtcUtc) + ",\"src\":" + String(p.st.src) +
           ",\"lastNtp\":" + String(p.st.lastNtpUtc) + ",\"lastCorrection\":" + String(p.st.lastCorrectionS) +
           ",\"ntpOn\":" + b(p.ntpOn) + ",\"server\":" + q(p.server) + ",\"minValid\":" + String(p.minValidUtc) + "}");
}

void handleTimeSet() {
  uint64_t ms = strtoull(server.arg("utc_ms").c_str(), nullptr, 10);
  if (!ms) { sendText(400, "utc_ms is required."); return; }
  ytime::SetResult r;
  if (!time_svc::requestSet((uint32_t)(ms / 1000), r)) { sendText(503, "Busy, try again."); return; }
  switch (r) {
    case ytime::SetResult::Ok: sendText(200, "Time set from this device."); break;
    case ytime::SetResult::NtpWins: sendText(409, "Not changed: the time is already confirmed by NTP."); break;
    case ytime::SetResult::Invalid: sendText(400, "Not changed: the time is not plausible."); break;
    default: sendText(500, "System time set, but the RTC could not be written."); break;
  }
}

void handleTimeNtp() {
  String name = server.arg("server");
  name.trim();
  if (name.length() > 63) { sendText(400, "Server name is too long."); return; }
  bool on = argLong("on", 1) != 0;
  bool ok = time_svc::requestNtp(on, name.c_str());
  sendText(ok ? 200 : 503, !ok ? String("Busy, try again.")
                               : on ? "NTP on." + (name.length() ? " Server: " + name : String("")) : String("NTP off."));
}

// ---------- simulation (prototype builds only) ----------

#if YM_PROTOTYPE
void handleSimGet() {
  sensors::Snapshot s = sensors::snapshot();
  sendJson("{\"on\":" + String(b(s.sim)) + ",\"scenario\":" + q(simScenarioName(s.scenario)) +
           ",\"scenarios\":[\"normal\",\"longrun\",\"faults\"]}");
}

void handleSimPost() {
  String r;
  bool on = argLong("on") != 0;
  uint8_t sc = SIM_NORMAL;
  if (on && server.hasArg("scenario") && !simScenarioFromName(server.arg("scenario").c_str(), sc)) {
    sendText(400, "Unknown scenario.");
    return;
  }
  bool ok = sensors::request(on ? sensors::CmdType::SimOn : sensors::CmdType::SimOff, r, sc);
  sendText(ok ? 200 : 503, r);
}
#endif

// ---------- cloud (server binding) ----------

void handleCloudGet() {
  ysync::Status s = cloud::status();
  static const char* kClaim[] = {"none", "pending", "linked"};
  static const char* kResult[] = {"idle",    "queued",      "sent",   "conflict", "invalid", "toomany",
                                  "mailnotsent", "failed", "limit",    "blocked", "mailoff",
                                  "noserver"};  // ysync::ClaimResult order
  String j = "{\"server\":" + q(cloud::serverUrl()) + ",\"deviceId\":" + q(s.deviceId) +
             ",\"sync\":" + b(cloud::syncEnabled()) + ",\"conflict\":" + b(s.conflict) + ",\"blocked\":" + b(s.blocked) +
             ",\"serverTimeUtc\":" + String(s.serverTimeUtc) + ",\"claimSentAt\":" + String(s.claimSentAt) + ",\"registered\":" + b(s.registered) + ",\"claim\":\"" + kClaim[(int)s.claim] + "\",\"email\":" +
             q(s.email) + ",\"sentTo\":" + q(s.sentTo) + ",\"heartbeatS\":" + String(s.heartbeatEveryS) + ",\"connected\":" + b(s.connected) + ",\"goodLink\":" + b(s.goodLink) +
             ",\"lastSendUtc\":" + String(s.lastSendUtc) + ",\"unsent\":" + String(s.unsent) +
             ",\"retryInS\":" + String(s.retryInS) + ",\"claimRetryInS\":" + String(s.claimRetryInS) +
             ",\"lastStatus\":" + String(s.lastStatus) +
             ",\"claimResult\":\"" + kResult[(int)s.claimResult] + "\",\"channels\":" +
             (s.channels ? q(s.channelsRev) : String("null")) + ",\"channelsSent\":" + b(s.channelsSent) + ",\"channelsV\":" + String(s.channelsV) + "}";
  sendJson(j);
}

void handleCloudClaim() {
  String e = server.arg("email");
  e.trim();
  if (cloud::requestClaim(e.c_str()) != ysync::ClaimResult::Queued) {
    sendText(400, "Enter a valid e-mail address.");
    return;
  }
  sendText(200, "Sending the request to the server...");
}

void handleCloudUnlink() {
  if (server.arg("confirm") != "UNLINK") { sendText(400, "Type UNLINK to confirm."); return; }
  cloud::requestUnlink();
  sendText(200, "Local link state erased. To remove the link on the server, remove this boat on the website.");
}

void handleCloudSync() {
  bool on = argLong("on") != 0;
  if (!cloud::setSync(on)) { sendText(500, "Could not save the setting."); return; }
  sendText(200, on ? "Sending to the server is on." : "Sending to the server is off.");
}

// ---------- reset ----------

void handleReset() {
  if (server.arg("confirm") != "RESET") { sendText(400, "Type RESET to confirm."); return; }
  sendText(200, "Factory reset: Wi-Fi networks, access point password and the local link state are erased. Restarting.");
  delay(300);
  health::factoryReset(3);
}

void setupRoutes() {
  static const char* hdrs[] = {"Origin", yweb::kPageHeader};
  server.collectHeaders(hdrs, 2);  // Host is always kept (hostHeader())
  server.on("/", HTTP_GET, []() { server.send_P(200, "text/html; charset=utf-8", INDEX_HTML); });
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/sensors", HTTP_GET, handleSensors);
  server.on("/api/sensors/config", HTTP_GET, handleConfigGet);
  server.on("/api/sensors/config", HTTP_POST, guarded(handleConfigPost));
  server.on("/api/sensors/zero", HTTP_POST, guarded(handleZero));
  server.on("/api/sensors/calibrate", HTTP_POST, guarded(handleCalibrate));
  server.on("/api/sensors/renumber", HTTP_POST, guarded(handleRenumber));
  server.on("/api/sensors/channels", HTTP_POST, guarded(handleChannelsPost));
  server.on("/api/sensors/cards", HTTP_GET, handleCards);
  server.on("/api/sensors/channel", HTTP_POST, guarded(handleChannelPost));
  server.on("/api/sensors/main", HTTP_POST, guarded(handleMainPump));
  server.on("/api/sensors/probe", HTTP_POST, guarded(handleProbe));
  server.on("/api/log", HTTP_GET, handleLog);
  server.on("/api/log.csv", HTTP_GET, handleCsv);
  server.on("/api/summary", HTTP_GET, handleSummary);
  server.on("/api/log/stats", HTTP_GET, handleLogStats);
  server.on("/api/log/settings", HTTP_POST, guarded(handleLogSettings));
  server.on("/api/log/clear", HTTP_POST, guarded(handleLogClear));
  server.on("/api/wifi", HTTP_GET, handleWifiGet);
  server.on("/api/wifi/scan", HTTP_GET, guarded(handleScan));
  server.on("/api/wifi/add", HTTP_POST, guarded(handleWifiAdd));
  server.on("/api/wifi/delete", HTTP_POST, guarded([]() { handleWifiSlotCmd(NetCmdType::Delete, "Network deleted."); }));
  server.on("/api/wifi/connect", HTTP_POST, guarded([]() { handleWifiSlotCmd(NetCmdType::ConnectSlot, "Connecting..."); }));
  server.on("/api/wifi/priority", HTTP_POST, guarded([]() { handleWifiSlotCmd(NetCmdType::Priority, "Priority saved."); }));
  server.on("/api/ap", HTTP_POST, guarded(handleAp));
  server.on("/api/ap/password", HTTP_POST, guarded(handleApPassword));
  server.on("/api/time", HTTP_GET, handleTimeGet);
  server.on("/api/time", HTTP_POST, guarded(handleTimeSet));
  server.on("/api/time/ntp", HTTP_POST, guarded(handleTimeNtp));
#if YM_PROTOTYPE
  server.on("/api/sim", HTTP_GET, handleSimGet);
  server.on("/api/sim", HTTP_POST, guarded(handleSimPost));
#endif
  server.on("/api/reset", HTTP_POST, guarded(handleReset));
  server.on("/api/cloud", HTTP_GET, handleCloudGet);
  server.on("/api/cloud/claim", HTTP_POST, guarded(handleCloudClaim));
  server.on("/api/cloud/unlink", HTTP_POST, guarded(handleCloudUnlink));
  server.on("/api/cloud/sync", HTTP_POST, guarded(handleCloudSync));
  ota::registerRoutes(server);
  server.onNotFound([]() {
    if (server.method() == HTTP_OPTIONS) {  // no CORS preflight answers: other sites cannot add X-YM-Page (D103)
      server.send(405, "text/plain", "Not allowed.");
      return;
    }
    // Captive portal only for clients of the access point (decided by the local address).
    wifi_mgr::State s = wifi_mgr::state();
    if (s.apActive && server.client().localIP().toString() == wifi_mgr::ipString(s.apIp)) {
      server.sendHeader("Location", "http://" + wifi_mgr::ipString(s.apIp) + "/", true);
      server.send(302, "text/plain", "");
    } else {
      server.send(404, "text/plain", "Not found.");
    }
  });
}

}  // namespace

void setDeviceId(const char* id) { deviceId = id; }

bool allowWrite(bool reply) { return guardOk(reply); }

void taskFn(void*) {
  rtos::watchdogSubscribe();
  setupRoutes();
  server.begin();
  for (;;) {
    rtos::watchdogFeed();
    server.handleClient();
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

}  // namespace web_ui
