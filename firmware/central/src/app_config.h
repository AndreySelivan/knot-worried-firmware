#pragma once
// Build-time configuration of the central firmware.
#include <stdint.h>

#ifndef YM_FW_VERSION  // test builds override it (build.sh YM_VERSION=...)
#define YM_FW_VERSION "3.6.3"
#endif

// Prototype builds (-DYM_PROTOTYPE=1) add debug serial commands and the simulation (page tab,
// /api/sim, serial "sim"). Release builds leave it off. Secrets are never printed.
#ifndef YM_PROTOTYPE
#define YM_PROTOTYPE 0
#endif

namespace cfg {

// Watchdog (FIRMWARE_ARCHITECTURE.md section 4).
constexpr uint32_t kWdtTimeoutMs = 10000;

// Tasks: stack in bytes (ESP-IDF), priority, all pinned to core 1.
constexpr int kAppCore = 1;
constexpr uint32_t kStackNet = 6144;
constexpr uint32_t kStackWeb = 12288;
constexpr uint32_t kStackLog = 6144;
constexpr uint32_t kStackIo = 3072;
constexpr uint32_t kStackSens = 6144;
constexpr uint32_t kStackSync = 12288;  // TLS handshake runs in this task
constexpr unsigned kPrioNet = 4;
constexpr unsigned kPrioWeb = 1;  // = loopTask: request parsing busy-waits and firmware uploads share the core (D99)
constexpr unsigned kPrioLog = 3;
constexpr unsigned kPrioIo = 2;
constexpr unsigned kPrioSens = 4;
constexpr unsigned kPrioSync = 1;  // = loopTask: TLS handshakes (seconds of CPU) share the core with the supervisor (D95)

// Queues.
constexpr unsigned kQueueLog = 64;
constexpr unsigned kQueueNetCmd = 8;
constexpr unsigned kQueueSensCmd = 4;

// Wi-Fi (M2a). Connection timings live in core/wifi_logic.h (FsmTimings).
constexpr uint32_t kApRetryMs = 10000;       // AP start failed: try again after this
constexpr uint32_t kFailFastAfterMs = 500;   // ignore stale "failed" status right after begin()
constexpr uint32_t kScanWaitMs = 20000;      // page / serial waits this long for a scan

// Sensors (FIRMWARE_ARCHITECTURE.md section 7, decision D57).
constexpr uint32_t kSensorTickMs = 100;        // current: 10 readings per second
constexpr uint32_t kSensorSettleMs = 20;       // current sensor output settles after power-on
constexpr uint32_t kVoltageEveryMs = 1000;
constexpr uint32_t kTempEveryMs = 5000;
constexpr uint32_t kHumidityEveryMs = 10000;
constexpr uint32_t kRestoreChunk = 256;  // log records read per lock when restoring last recorded values (D100)
constexpr uint32_t kRestoreMaxMs = 15000;  // at most this long at start (D111 section 12.1: edges within 60 s)
constexpr uint32_t kReprobeEveryMs = 60000;    // look for missing sensors again
constexpr uint32_t kDaySaveEveryMs = 3600000;  // current day summary to NVS
constexpr uint8_t kVoltageAverage = 4;         // conversions averaged per voltage reading
constexpr uint8_t kZeroSamples = 20;           // current zero calibration: 2 s
constexpr uint16_t kInternalAdcSamples = 64;   // built-in ADC: samples averaged per current reading

// Event log.
constexpr uint32_t kLogFlushMs = 5000;

// Time (time_svc).
constexpr uint32_t kI2cHz = 100000;               // DS3231 bus speed
constexpr uint32_t kNtpSyncEveryMs = 6UL * 3600 * 1000;  // SNTP re-sync

// Power (FIRMWARE_ARCHITECTURE.md section 10).
constexpr uint32_t kCpuMhz = 80;

// Self-test and OTA confirmation (FIRMWARE_ARCHITECTURE.md sections 13-14).
constexpr uint32_t kSelfTestAtMs = 10000;
constexpr uint32_t kOtaRollbackAtMs = 120000; // a new image that has not passed by then is rolled back

// t_sync supervision (D114, core/sync_watch.h); a prototype build may shorten it: YM_EXTRA="-DYM_SYNC_STALL_MS=120000".
#ifndef YM_SYNC_STALL_MS
#define YM_SYNC_STALL_MS (15ULL * 60 * 1000)
#endif
constexpr uint64_t kSyncStallMs = YM_SYNC_STALL_MS;

// Supervisor.
constexpr uint32_t kTaskReportFirstMs = 3000;
constexpr uint32_t kTaskReportEveryMs = 300000;

}  // namespace cfg
