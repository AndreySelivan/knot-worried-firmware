#pragma once
// Event types and the event input passed through q_log.
// Portable: no Arduino or ESP-IDF headers (also built by host tests).
#include <stdint.h>
#include <string.h>

namespace ylog {

// Event type codes (FIRMWARE_ARCHITECTURE.md section 8, decisions D52-D53).
enum EventType : uint8_t {
  EV_BOOT = 1,
  EV_WIFI_CONNECTED = 2,
  EV_WIFI_LOST = 3,
  EV_AP_ON = 4,
  EV_AP_OFF = 5,
  EV_DEBUG_VALUE = 6,  // current by step, debug profile only
  EV_PUMP_ON = 10,
  EV_PUMP_OFF = 11,
  EV_PUMP_LONG_RUN = 12,
  EV_VALUE = 13,
  EV_SENSOR_MISSING = 14,
  EV_SERVER_CONNECTED = 15,
  EV_SERVER_LOST = 16,
  EV_SENSOR_LOST = 17,
  EV_SENSOR_FOUND = 18,
  EV_SENSOR_RANGE = 19,
  EV_OTA_STARTED = 20,
  EV_OTA_APPLIED = 21,
  EV_OTA_CONFIRMED = 22,
  EV_OTA_ROLLED_BACK = 23,
  EV_OTA_REJECTED = 24,
  EV_WATER_ON = 25,   // bilge water appeared
  EV_WATER_OFF = 26,  // water gone; u32 seconds it was there
  EV_SENSOR_UNSTABLE = 27,  // u32 answer changes in the last hour
  EV_NO_VOLTAGE = 28,       // voltage channel fell below 1 V during work (measurement layout)
  EV_VOLTAGE_BACK = 29,     // voltage back after NO_VOLTAGE
  EV_SETTINGS_CHANGED = 30,
  EV_TIME_SYNCED = 31,
  EV_RTC_FAULT = 32,
  EV_TIME_SET_BY_USER = 33,
  EV_RTC_DETECTED = 34,
  EV_RTC_MISSING = 35,
  EV_TIME_ANCHOR = 36,
  EV_CALIBRATED = 37,
  EV_SETTINGS_SCHEMA_NEWER = 38,
  EV_SETTINGS_MIGRATED = 39,
  EV_ALARM_RAISED = 40,
  EV_ALARM_CLEARED = 41,
  EV_SIM_ON = 45,
  EV_SIM_OFF = 46,
  EV_LOG_CLEARED = 50,
  EV_FACTORY_RESET = 51,
  EV_LOG_OVERWRITTEN_UNSENT = 52,
  EV_SELF_TEST = 53,
  EV_WATCHDOG_RESET = 54,  // work class; value = esp_reset_reason, source = task number (D97)
  EV_SERVER_BLOCKED = 55,    // work class; 403 "Not available": device or e-mail refused; value = 403 (D102)
  EV_SERVER_UNBLOCKED = 56,  // work class; first other HTTP answer after BLOCKED; value = its status (D102)
  EV_LOG_DROPPED = 250,
};

// Logging profiles (ym-log/profile, default work, D75). Debug-class types (service events: Wi-Fi,
// access point, server, time setting and sync, update start, self-test, settings) are not stored in the
// work profile; the debug profile stores everything. docs/EVENT_TYPES.json "class" lists the same.
constexpr uint8_t PROFILE_WORK = 0;
constexpr uint8_t PROFILE_DEBUG = 1;
inline bool isDebugType(uint8_t type) {
  switch (type) {
    case EV_WIFI_CONNECTED: case EV_WIFI_LOST: case EV_AP_ON: case EV_AP_OFF: case EV_DEBUG_VALUE:
    case EV_SERVER_CONNECTED: case EV_SERVER_LOST:
    case EV_OTA_STARTED:  // OTA_APPLIED / CONFIRMED / ROLLED_BACK / REJECTED are work class since 3.5.0 (D93)
    case EV_SETTINGS_CHANGED: case EV_TIME_SYNCED: case EV_TIME_SET_BY_USER: case EV_RTC_DETECTED:
    case EV_CALIBRATED: case EV_SETTINGS_SCHEMA_NEWER: case EV_SETTINGS_MIGRATED:
    case EV_SIM_ON: case EV_SIM_OFF: case EV_SELF_TEST:
      return true;
    default:
      return false;
  }
}
inline bool storedInProfile(uint8_t type, uint8_t profile) { return profile != PROFILE_WORK || !isDebugType(type); }
// Only the first TIME_ANCHOR of a boot restores time (SERVER_API.md); the work profile drops the later ones.
inline bool storedInProfile(uint8_t type, uint8_t profile, bool bootAnchored) {
  if (type == EV_TIME_ANCHOR && profile == PROFILE_WORK && bootAnchored) return false;
  return storedInProfile(type, profile);
}

// Record sources (section 7): 0 = the central itself, otherwise a channel or a device.
constexpr uint32_t SRC_CENTRAL = 0;
constexpr uint32_t SRC_VOLT = 0x11;      // + 0..3: V1..V4
constexpr uint32_t SRC_CURRENT = 0x21;   // + 0..1: I1, I2 (pumps)
constexpr uint32_t SRC_TEMP = 0x31;      // + 0..7: DS18B20 T1..T8
constexpr uint32_t SRC_HUMIDITY = 0x41;
constexpr uint32_t SRC_SHT_TEMP = 0x42;
constexpr uint32_t SRC_WATER = 0x51;     // bilge water sensor (two electrodes)
constexpr uint32_t SRC_DEV_ADS_V = 0x61;
constexpr uint32_t SRC_DEV_ADS_I = 0x62;
constexpr uint32_t SRC_DEV_INA = 0x63;  // INA226, voltage of channel 1
constexpr uint32_t SRC_DEV_SHT = 0x64;
constexpr uint32_t SRC_DEV_INA2 = 0x65;  // INA226 #2 (0x41), D108
// INA226 #3 (0x42) and #4 (0x43), 3.6.0 (D111, owner decision).
constexpr uint32_t SRC_DEV_INA3 = 0x66;
constexpr uint32_t SRC_DEV_INA4 = 0x67;

// Measurement metric / unit codes (VALUE, ALARM_*, SENSOR_RANGE, PUMP_ON).
enum Metric : uint8_t { MET_VOLTAGE = 1, MET_CURRENT = 2, MET_TEMPERATURE = 3, MET_HUMIDITY = 4, MET_WATER = 5 };
enum Unit : uint8_t { UNIT_V = 1, UNIT_A = 2, UNIT_C = 3, UNIT_RH = 4, UNIT_STATE = 5 };  // water: 1000 wet, 0 dry

// CALIBRATED data[4]: what changed.
constexpr uint8_t CAL_ZERO = 1, CAL_GAIN = 2, CAL_OFFSET = 3;
constexpr uint8_t CAL_SHUNT_ZERO = 4;  // INA226 shunt zero, value in nV (D106); CAL_GAIN on a pump = current gain

enum Severity : uint8_t { SEV_INFO = 0, SEV_WARN = 1, SEV_ALARM = 2 };

// Record flag bits.
constexpr uint8_t LF_SENT = 0x01;
constexpr uint8_t LF_TRUST_MASK = 0x06;
constexpr uint8_t LF_TRUST_SHIFT = 1;
constexpr uint8_t LF_THRESHOLD = 0x08;
constexpr uint8_t LF_SIM = 0x10;
constexpr uint8_t LF_REFERENCE = 0x20;  // VALUE: first record of a channel; ALARM_RAISED: evaluation started out of norm
// ALARM_* edges (D111, docs/SERVER_API_CHANNELS_V2_DRAFT.md section 7).
constexpr uint8_t LF_ENDED = 0x40;  // ALARM_CLEARED: the channel is no longer evaluated (not "back to normal")
constexpr uint8_t LF_HIGH = 0x80;   // ALARM_RAISED: above the upper bound

// SETTINGS_CHANGED group ids.
enum SettingsGroup : int32_t { SG_WIFI = 1, SG_SERVER = 2, SG_AP = 3, SG_SENSORS = 4, SG_LOG = 5 };

inline void putU32(uint8_t* p, uint32_t v) {
  p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
inline uint32_t getU32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline void putU16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
inline uint16_t getU16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

// What a producer hands to t_log. seq, time and boot id are added by the log.
struct LogEventInput {
  uint8_t type = 0;
  uint8_t severity = SEV_INFO;
  uint8_t flags = 0;     // SENT/THRESHOLD/SIM/REFERENCE; time trust is set by the log
  uint32_t source = 0;   // channel or device (SRC_*), 0 = central
  uint8_t data[6] = {};  // layout depends on type

  static LogEventInput make(uint8_t type, uint8_t severity = SEV_INFO, uint32_t source = 0) {
    LogEventInput e;
    e.type = type; e.severity = severity; e.source = source;
    return e;
  }
  // Generic "value" layout: i32 in bytes 0..3.
  LogEventInput& value(int32_t v) { putU32(data, (uint32_t)v); return *this; }
  LogEventInput& count(uint32_t v) { putU32(data, v); return *this; }
  // VALUE / ALARM layout: i32 value_milli, u8 metric, u8 unit.
  LogEventInput& measurement(int32_t milli, uint8_t metric, uint8_t unit) {
    putU32(data, (uint32_t)milli); data[4] = metric; data[5] = unit; return *this;
  }
  // PUMP_OFF layout: u32 duration_s, u16 peak current in 0.01 A.
  LogEventInput& pumpOff(uint32_t durationS, uint16_t peakCa) {
    putU32(data, durationS); putU16(data + 4, peakCa); return *this;
  }
  LogEventInput& flag(uint8_t f) { flags |= f; return *this; }
  int32_t valueI32() const { return (int32_t)getU32(data); }
};

}  // namespace ylog
