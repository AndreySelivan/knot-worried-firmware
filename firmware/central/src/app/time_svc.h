#pragma once
// time_svc on the board: DS3231 over I2C, SNTP, system clock. Logic lives in core/time_core.
// begin()/tick()/commands run in loopTask; stamp() is safe from any task and never blocks on I2C.
#include <Arduino.h>

#include "../core/event_log.h"
#include "../core/time_core.h"

namespace time_svc {

void begin();                 // after storage::begin(), before log_task::begin()
void tick();                  // from the supervisor
ylog::Stamp stamp();          // UTC (0 = unknown), trust, uptime for a log record
uint32_t nowUtc();            // 0 = unknown
ytime::SetResult setByUser(uint32_t utc);  // loopTask only (`settime`); the page uses requestSet()
String iso(uint32_t utc);     // "2026-11-06T12:34:56Z" or "unknown"

// For the page (any task). Status is refreshed by loopTask every few seconds.
struct PageStatus {
  ytime::TimeStatus st;
  uint32_t minValidUtc;
  bool ntpOn;
  bool sntpStarted;
  char server[64];
};
PageStatus pageStatus();
// Executed by loopTask on its next tick; waits for the result.
bool requestSet(uint32_t utc, ytime::SetResult& result, uint32_t timeoutMs = 3000);
bool requestNtp(bool on, const char* server, uint32_t timeoutMs = 3000);  // server "" = keep
// Prototype serial commands: rtcstatus, settime <unix_utc>, ntpsync, ntpoff, ntpon, rtctemp, rtcprobe <s>.
bool handleCommand(const String& line, Print& out);

}  // namespace time_svc
