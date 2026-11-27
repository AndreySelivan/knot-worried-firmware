#include "web_ui.h"

#include <WebServer.h>
#include <WiFi.h>

#include <vector>

#include "../app_config.h"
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

String voltSourceJson(VoltSource v) {
  switch (v) {
    case VoltSource::Ina226: return "{\"name\":\"INA226 (0x40)\",\"limitMv\":" + String(kInaLimitMv) + "}";
    case VoltSource::AdsDivider: return "{\"name\":\"ADS1115 #1 + 21:1 divider\",\"limitMv\":" + String(kAdsDividerLimitMv) + "}";
    default: return "{\"name\":\"none\",\"limitMv\":0}";
  }
}

String currentSourceJson(CurrentSource c) {
  switch (c) {
    case CurrentSource::Ads: return "{\"name\":\"ADS1115 #2 (0x49) A0\",\"limitMa\":" + String(kCurrentLimitMa) + "}";
    case CurrentSource::InternalAdc: return "{\"name\":\"built-in ADC, GPIO 1\",\"limitMa\":" + String(kCurrentLimitMa) + "}";
    default: return "{\"name\":\"none\",\"limitMa\":0}";
  }
}

String sensorsJson(const sensors::Snapshot& s) {
  String j = "{\"presence\":{\"adsVolt\":" + q(presName(s.adsVolt)) + ",\"adsCurrent\":" + q(presName(s.adsCurrent)) +
             ",\"ina\":" + q(presName(s.ina)) + ",\"sht\":" + q(presName(s.sht)) + ",\"temps\":" + String(s.temps) + "},";
  j += "\"sources\":{\"volt\":[";
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch) j += String(ch ? "," : "") + voltSourceJson(s.voltSource[ch]);
  j += "],\"current\":[";
  for (uint8_t ch = 0; ch < kCurrentChannels; ++ch)
    j += String(ch ? "," : "") + currentSourceJson(s.currentSource[ch]).substring(0, currentSourceJson(s.currentSource[ch]).length() - 1) +
         ",\"nodeUv\":" + String(s.nodeUv[ch]) + "}";
  j += "]},\"volt\":[";
  bool first = true;
  for (uint8_t ch = 0; ch < kVoltChannels; ++ch) {
    if (!s.cfg.voltOn(ch)) continue;
    if (!first) j += ",";
    first = false;
    j += "{\"ch\":" + String(ch + 1) + ",\"name\":" + q(ch ? s.cfg.names[ch - 1] : "Pump supply") +
         ",\"mv\":" + reading(s.volt[ch]) + ",\"alarm\":" + b(s.alarm[ch]) +
         ",\"noVolt\":" + b(s.noVolt[ch]) + "}";
  }
  j += "],\"pumps\":[";
  for (uint8_t ch = 0; ch < s.cfg.currentChannels; ++ch) {
    if (ch) j += ",";
    j += "{\"ch\":" + String(ch + 1) + ",\"ma\":" + reading(s.amps[ch]) + ",\"running\":" + b(s.pumpRunning[ch]) +
         ",\"runS\":" + String(s.pumpRunS[ch]) + ",\"peakMa\":" + String(s.pumpPeakMa[ch]) + "}";
  }
  j += "],\"temps\":[";
  for (uint8_t i = 0; i < s.temps; ++i) {
    if (i) j += ",";
    j += "{\"n\":" + String(i + 1) + ",\"mc\":" + reading(s.temp[i]) + ",\"state\":" + q(presName(s.tempPresence[i])) +
         ",\"alarm\":" + b(s.alarm[kVoltChannels + i]) + "}";
  }
  j += "],\"rh\":" + reading(s.rh) + ",\"enclosure\":" + reading(s.enclosure) + ",\"today\":" + dayJson(s.today);
  const WaterView& w = s.water;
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
       ",\"gapS\":" + String(c.gapS) + ",\"profile\":" + q(log_task::getProfile() ? "debug" : "work") + "}";
  return j;
}

void handleConfigGet() { sendJson(configJson(sensors::snapshot().cfg)); }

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
  if (const char* why = c.validate()) { sendText(400, String("Not saved: ") + why + "."); return; }
  String r;
  bool ok = sensors::request(sensors::CmdType::SetConfig, r, 0, 0, &c);
  if (ok) cloud::limitsChanged();
  sendText(ok ? 200 : 503, r);
}

void handleZero() {
  String r;
  bool ok = sensors::request(sensors::CmdType::Zero, r);
  sendText(ok && r.startsWith("zero calibrated") ? 200 : 409, r);
}

void handleCalibrate() {
  long ch = argLong("ch"), mv = argLong("ref_mv");
  if (ch < 1 || ch > 4 || mv <= 0) { sendText(400, "Channel 1-4 and a reference voltage in mV are required."); return; }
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
               ",\"flags\":" + String(r.flags) + ",\"text\":" + web_ui::q(eventText(r.type, r.severity, r.source, r.data)) + "}";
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
      String text = eventText(r.type, r.severity, r.source, r.data);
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
  static const char* kResult[] = {"idle",    "queued",     "sent",   "conflict", "invalid",
                                  "toomany", "mailfailed", "failed", "limit",    "blocked"};  // ysync::ClaimResult order
  String j = "{\"server\":" + q(cloud::serverUrl()) + ",\"deviceId\":" + q(s.deviceId) +
             ",\"sync\":" + b(cloud::syncEnabled()) + ",\"conflict\":" + b(s.conflict) + ",\"blocked\":" + b(s.blocked) +
             ",\"serverTimeUtc\":" + String(s.serverTimeUtc) + ",\"claimSentAt\":" + String(s.claimSentAt) + ",\"registered\":" + b(s.registered) + ",\"claim\":\"" + kClaim[(int)s.claim] + "\",\"email\":" +
             q(s.email) + ",\"sentTo\":" + q(s.sentTo) + ",\"heartbeatS\":" + String(s.heartbeatEveryS) + ",\"connected\":" + b(s.connected) + ",\"goodLink\":" + b(s.goodLink) +
             ",\"lastSendUtc\":" + String(s.lastSendUtc) + ",\"unsent\":" + String(s.unsent) +
             ",\"retryInS\":" + String(s.retryInS) + ",\"lastStatus\":" + String(s.lastStatus) +
             ",\"claimResult\":\"" + kResult[(int)s.claimResult] + "\"}";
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
  sendText(200, "Local link state erased. To remove the link on the server, remove this yacht on the website.");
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
