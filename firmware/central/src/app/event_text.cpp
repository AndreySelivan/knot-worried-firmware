#include "event_text.h"

#include "rtos.h"
#include "time_svc.h"
#include "wifi_mgr.h"

using namespace ylog;

// Journal sources of the channels added in 3.5.12 (D108): their code always names the same channel.
String sourceName(uint32_t source) {
  if (source >= SRC_VOLT && source < SRC_VOLT + 4) return "V" + String(source - SRC_VOLT + 1);
  if (source >= SRC_VOLT + 4 && source < SRC_VOLT + 8) return "INA226 #" + String(source - SRC_VOLT - 3) + " voltage";
  if (source == SRC_VOLT + 8) return "divider 1 voltage";
  if (source >= SRC_CURRENT && source < SRC_CURRENT + 2) return "pump " + String(source - SRC_CURRENT + 1);
  if (source == SRC_CURRENT + 2) return "clamp 1 current";
  if (source >= SRC_CURRENT + 3 && source < SRC_CURRENT + 7) return "INA226 #" + String(source - SRC_CURRENT - 2) + " current";
  if (source >= SRC_TEMP && source < SRC_TEMP + 8) return "T" + String(source - SRC_TEMP + 1);
  switch (source) {
    case SRC_CENTRAL:    return "central";
    case SRC_HUMIDITY:   return "humidity";
    case SRC_SHT_TEMP:   return "enclosure temperature";
    case SRC_WATER:      return "bilge water sensor";
    case SRC_DEV_ADS_V:  return "ADS1115 #1 (voltages)";
    case SRC_DEV_ADS_I:  return "ADS1115 #2 (current)";
    case SRC_DEV_INA:    return "INA226 #1 (0x40)";
    case SRC_DEV_INA2:   return "INA226 #2 (0x41)";
    case SRC_DEV_SHT:    return "humidity sensor (SHT)";
    default:             return "source " + String(source, HEX);
  }
}

String measurementText(const uint8_t data[6]) {
  int32_t milli = (int32_t)getU32(data);
  const char* unit = data[5] == UNIT_V ? " V" : data[5] == UNIT_A ? " A" : data[5] == UNIT_C ? " C"
                   : data[5] == UNIT_RH ? " %RH" : "";
  int decimals = data[5] == UNIT_V || data[5] == UNIT_A ? 2 : 1;
  return String(milli / 1000.0, decimals) + unit;
}

String eventText(uint8_t type, uint8_t severity, uint32_t source, const uint8_t data[6], uint8_t flags) {
  int32_t v = (int32_t)getU32(data);
  String src = sourceName(source);
  if (type >= EV_SENSOR_MISSING && type <= EV_SENSOR_FOUND && source >= SRC_CURRENT && source < SRC_CURRENT + 2)
    src = "current sensor of pump " + String(source - SRC_CURRENT + 1) + " (no signal at the ADC)";
  else if (type >= EV_SENSOR_MISSING && type <= EV_SENSOR_FOUND && source >= SRC_CURRENT && source < SRC_CURRENT + 7)
    src += " (no signal)";
  if (source == SRC_WATER) {
    if (type == EV_SENSOR_MISSING) return "Water sensor fault at start (leak to ground, short or broken wire)";
    if (type == EV_SENSOR_LOST) return "Water sensor fault (leak to ground, short or broken wire)";
    if (type == EV_SENSOR_FOUND) return "Water sensor working";
    if (type == EV_SENSOR_UNSTABLE) return "Water sensor unstable: " + String((uint32_t)v) + " changes in the last hour";
  }
  // "Pump 1" / "Pump 2" as before; a pump on another current channel (D108) is named by its channel.
  String pump = source >= SRC_CURRENT && source < SRC_CURRENT + 2 ? String(source - SRC_CURRENT + 1)
                                                                  : "(" + sourceName(source) + ")";
  switch (type) {
    case EV_BOOT:            return "Central module started (reset reason " + String(v) + ")";
    case EV_WIFI_CONNECTED:  return v < 0 ? String("Wi-Fi connected") : "Wi-Fi connected (slot " + String(v) + ")";
    case EV_SERVER_CONNECTED: return "Server answers (HTTP " + String(v) + ")";
    case EV_SERVER_LOST:     return "Server not reachable (" + (v > 0 ? "HTTP " + String(v) : String("no connection")) + ")";
    case EV_SERVER_BLOCKED:  return "Server refuses this device or e-mail (HTTP " + String(v) + " Not available), next try in 6 h";
    case EV_SERVER_UNBLOCKED: return "Server no longer refuses this device (HTTP " + String(v) + ")";
    case EV_STORAGE_FAULT: {
      String part = source == SRC_PART_NVS_SEC ? "Secrets storage (nvs_sec)" : "Settings storage (nvs)";
      String what = data[4] == STORAGE_ERASED ? "erased, settings start empty"
                    : data[4] == STORAGE_ERASED_BY_RESET ? "erased by the factory reset; new device key, link again"
                                                         : "kept as it is, not usable; a factory reset erases it";
      return part + " unusable (error 0x" + String((uint32_t)v, HEX) + "): " + what;
    }
    case EV_WIFI_LOST:       return v < 0 ? String("Wi-Fi network from the setup page did not connect")
                                          : "Wi-Fi connection lost (slot " + String(v) + ")";
    case EV_AP_ON: {
      uint8_t idx = data[4] < ywifi::kApSubnetCount ? data[4] : 0;
      return String("Access point enabled (") + (data[5] ? "WPA2" : "open") + ", " +
             wifi_mgr::ipString(ywifi::kApSubnets[idx].ip) + ")";
    }
    case EV_AP_OFF:
      if (severity >= SEV_WARN) return "Could not start access point";
      if (v == ywifi::AP_OFF_IDLE) return "Access point disabled (no clients, idle timeout)";
      return "Access point disabled by user";
    case EV_DEBUG_VALUE:     return "Current " + src + ": " + measurementText(data);
    case EV_PUMP_ON:         return "Pump " + pump + " started (" + measurementText(data) + ")";
    case EV_PUMP_OFF:        return "Pump " + pump + " stopped after " + String(getU32(data)) + " s, peak " +
                                    String(getU16(data + 4) / 100.0, 2) + " A";
    case EV_PUMP_LONG_RUN:   return "Pump " + pump + " running longer than " + String(v) + " min";
    case EV_VALUE:
      if (source == SRC_WATER) return String("Bilge water at start: ") + (v ? "WATER" : "dry");
      return src + ": " + measurementText(data);
    case EV_WATER_ON:        return "Water in the bilge (" + (v > 0 ? String(v) + " ohm" : String("low resistance")) + ")";
    case EV_WATER_OFF:       return "Bilge dry again after " + String((uint32_t)v) + " s of water";
    case EV_SENSOR_MISSING:  return "Sensor not found at start: " + src;
    case EV_SENSOR_LOST:     return "Sensor stopped responding: " + src;
    case EV_SENSOR_FOUND:    return "Sensor detected: " + src;
    case EV_SENSOR_UNSTABLE: return "Sensor unstable: " + src + ", " + String((uint32_t)v) + " changes in the last hour";
    case EV_NO_VOLTAGE:      return "No voltage: " + src + " " + measurementText(data);
    case EV_VOLTAGE_BACK:    return "Voltage back: " + src + " " + measurementText(data);
    case EV_SENSOR_RANGE:    return "Reading beyond sensor range: " + src + " " + measurementText(data);
    case EV_CALIBRATED:
      if (data[4] == CAL_ZERO) return "Current zero calibrated: " + src + " " + String(v / 1e6, 4) + " V";
      if (data[4] == CAL_SHUNT_ZERO) return "Current zero calibrated: " + src + " INA226 shunt " + String(v / 1e6, 4) + " mV";
      if (data[4] == CAL_GAIN && source >= SRC_CURRENT && source < SRC_CURRENT + 7)
        return "Current gain calibrated: " + src + " " + String(v / 1e6, 6);
      if (data[4] == CAL_GAIN) return "Voltage gain calibrated: " + src + " " + String(v / 1e6, 6);
      return "Voltage offset calibrated: " + src + " " + String(v) + " mV";
    case EV_ALARM_RAISED: {  // D111: one state per channel with Priority; no voltage (< 1 V, not HIGH) is out of norm
      bool noVolt = data[5] == UNIT_V && (int32_t)getU32(data) < 1000 && !(flags & LF_HIGH);
      return String(noVolt ? "No voltage: " : flags & LF_HIGH ? "Out of normal range (above): " : "Out of normal range: ") + src +
             " " + measurementText(data) + (flags & LF_REFERENCE ? " (when checking started)" : "");
    }
    case EV_ALARM_CLEARED:
      if (flags & LF_ENDED) return "Not checked any more: " + src + " (no value for 30 s, Priority or normal range changed, channel off or moved, or simulation)";
      return "Back to normal: " + src + " " + measurementText(data);
    case EV_SETTINGS_CHANGED:
      if (v == SG_WIFI) return "Wi-Fi settings changed";
      if (v == SG_SERVER) return "Server address setting updated";
      if (v == SG_AP) return "Access point settings changed";
      if (v == SG_SENSORS) return "Sensor settings changed";
      if (v == SG_LOG) return "Log settings changed";
      return "Settings changed (group " + String(v) + ")";
    case EV_SETTINGS_SCHEMA_NEWER: return "Settings were written by newer firmware (schema " + String(v) + "); using defaults";
    case EV_SETTINGS_MIGRATED:     return "Settings migrated to schema " + String(v);
    case EV_TIME_SYNCED:     return "Time synchronized by NTP (RTC correction " + String(v) + " s)";
    case EV_RTC_FAULT:
      if (v == 1) return "RTC oscillator stopped (OSF): stored time not trusted";
      if (v == 2) return "RTC module not responding";
      return "RTC fault (" + String(v) + ")";
    case EV_TIME_SET_BY_USER: return "Time set by user (previous " + time_svc::iso((uint32_t)v) + ")";
    case EV_RTC_DETECTED:    return "RTC module detected";
    case EV_RTC_MISSING:     return "RTC module not found; time unknown until NTP or manual set";
    case EV_TIME_ANCHOR:     return "Time anchor (utc - uptime = " + String((uint32_t)v) + ")";
    case EV_OTA_STARTED:     return "Firmware update started";
    case EV_OTA_APPLIED:     return v == 1 ? "Firmware update from the server written; restarting" : "Firmware update written; restarting";
    case EV_OTA_CONFIRMED:   return "New firmware confirmed after self-test";
    case EV_OTA_ROLLED_BACK: return "Firmware update rolled back to the previous version";
    case EV_OTA_REJECTED:    return "Firmware update rejected (code " + String(v) + ")";
    case EV_SIM_ON:          return "Simulation started (scenario " + String(v) + ")";
    case EV_SIM_OFF:         return "Simulation stopped";
    case EV_LOG_CLEARED:     return "Event log cleared (new epoch " + String((uint32_t)v, HEX) + ")";
    case EV_FACTORY_RESET:   return "Factory reset (" + String(v == 1 ? "BOOT button" : v == 3 ? "page" : "serial") + ")";
    case EV_LOG_OVERWRITTEN_UNSENT: return String((uint32_t)v) + " unsent log records overwritten";
    case EV_WATCHDOG_RESET:
      if (v == WDT_SOFT_SYNC)
        return "Restarted by the supervisor: task " + String(rtos::taskName((int)source)) + " made no progress";
      return String("Restarted by the ") + (v == 6 ? "task" : v == 5 ? "interrupt" : "system") +
             " watchdog" + (source ? ", task " + String(rtos::taskName((int)source)) : String(""));
    case EV_CRASH_DUMP: {
      if (data[5] & CRASH_UNREADABLE) return String("Crashed before this start (core dump unreadable)");
      char pc[12];
      snprintf(pc, sizeof(pc), "0x%08lx", (unsigned long)(uint32_t)v);
      return "Crashed before this start: task " + String(source ? rtos::taskName((int)source) : "not ours") + ", PC " + pc +
             ", cause " + String(data[4]) + ((data[5] & CRASH_OTHER_FIRMWARE) ? " (another firmware build)" : "");
    }
    case EV_SELF_TEST:       return v == 0 ? String("Self-test passed") : "Self-test failed (mask " + String(v, HEX) + ")";
    case EV_LOG_DROPPED:     return String((uint32_t)v) + " events dropped (queue full)";
    default:                 return "Event " + String(type) + " value " + String(v);
  }
}
