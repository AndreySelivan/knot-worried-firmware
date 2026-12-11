#pragma once
// t_log: the only writer of the event log (core/event_log on LittleFS).
// Other tasks post events with post(); readers use scan(), readPacked() and printStats().
#include <Arduino.h>
#include <vector>

#include "../core/channels.h"
#include "../core/daily_summary.h"
#include "../core/event_log.h"
#include "../core/log_query.h"
#include "../core/log_types.h"

namespace log_task {

bool begin(uint32_t deviceId);                  // after storage::begin(), before the task starts
void taskFn(void*);
bool post(const ylog::LogEventInput& ev);       // any task; never blocks, counts drops; stamps now
bool postAt(const ylog::LogEventInput& ev, const ylog::Stamp& when);  // with a stamp taken by the caller
bool flushNow(uint32_t timeoutMs);              // drain the queue and write pending records
bool writing();                                // the log or the day summary is being written to flash now
void printStats(Print& out);
// Logging profile (ym-log/profile): PROFILE_WORK drops debug-class events before they reach flash.
uint8_t getProfile();
bool setProfile(uint8_t p);
// Reads up to maxRecords records from fromSeq under the log lock, with their (restored) time.
// Returns the seq to continue from, or 0 when the log ended or cb returned false.
using ScanFn = bool (*)(const ylog::LogRecord& r, const ylog::RecordTime& t, void* ctx);
uint32_t scan(uint32_t fromSeq, uint32_t maxRecords, ScanFn cb, void* ctx);
// Newest first: up to maxRecords records with seq < beforeSeq (0 = from the newest) under the log lock.
// Returns the seq to continue from (pass it as beforeSeq), or 0 when the log ended or cb returned false.
using RecordFn = bool (*)(const ylog::LogRecord& r, void* ctx);
uint32_t scanBack(uint32_t beforeSeq, uint32_t maxRecords, RecordFn cb, void* ctx);

struct PageStats {
  bool available;
  ylog::LogStats log;
  uint32_t capacityBytes, bytesSinceBoot, bytes24h, summaries;
  bool fullDay;  // bytes24h covers a whole day (else: since boot)
  uint8_t profile;
};
PageStats pageStats();
// For the self-test (loopTask): log available and write errors since boot, without waiting for the log lock
// (a flash write can hold it for a second or more).
bool writeHealth(uint32_t& writeErrors);
bool clearLog();               // new epoch; first record LOG_CLEARED
// Channels v2 (D111): out of norm by source as the ALARM_* edges of this boot say, and the seq of the newest stored
// record ("lh", 0 = log empty), read in one moment ("chv.o" reflects exactly the edges with seq <= lh).
void edgeState(ysens::EdgeSet& out, uint32_t& lh);
// When the log last stored a record from any task (esp_timer ms; 0 = none in this boot), for the life sign (G2).
uint64_t lastAppendMs();
// Server sync (t_sync): packed 32-byte records with seq > afterSeq, oldest first; returns the count.
// Server sync (t_sync, every second): epoch, cursor, unsent count and log use, without reading the flash in the
// usual state (everything stored already sent, core/event_log.h).
struct SyncInfo {
  uint32_t epoch, sentSeq, unsent;
  uint8_t usedPct;
};
SyncInfo syncInfo();
size_t readPacked(uint32_t afterSeq, size_t max, uint8_t* out, uint32_t& firstSeq, uint32_t& lastSeq);
bool markSent(uint32_t seq);   // the server confirmed everything up to seq
bool setLogPct(uint8_t pct);   // 20..80

// Small long-term journal of daily summaries (LittleFS /sum).
bool appendSummary(const ysum::DayRecord& r);
void readSummaries(std::vector<ysum::DayRecord>& out);
void printFlashStats(Print& out);  // LittleFS segment writes since boot

}  // namespace log_task
