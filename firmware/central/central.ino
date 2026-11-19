/*
  Yacht Monitor Central
  Target: ESP32-S3 N16R8, Arduino-ESP32 3.3.12, partition layout D + nvs_sec.
  Architecture: docs/FIRMWARE_ARCHITECTURE.md. Decisions: docs/DESIGN_NOTES.md.

  setup() only starts modules and tasks; loop() is the supervisor.
*/
#include <Arduino.h>
#include <esp_system.h>

#include "src/app_config.h"
#include "src/app/cloud.h"
#include "src/app/health.h"
#include "src/app/io.h"
#include "src/app/log_task.h"
#include "src/app/ota.h"
#include "src/app/rtos.h"
#include "src/app/sensors.h"
#include "src/app/storage.h"
#include "src/app/time_svc.h"
#include "src/app/web_ui.h"
#include "src/app/wifi_mgr.h"

static char deviceId[24];

static void makeDeviceId() {
  uint64_t mac = ESP.getEfuseMac();
  snprintf(deviceId, sizeof(deviceId), "YM-%04X%08lX", (unsigned)(uint16_t)(mac >> 32),
           (unsigned long)(uint32_t)mac);
}

static void fail(const char* what) {
  Serial.printf("FATAL: %s. Restarting in 5 s.\n", what);
  delay(5000);
  ESP.restart();
}

void setup() {
  Serial.setTxBufferSize(4096);  // whole task report fits; avoids dropped bytes on USB CDC
  Serial.begin(115200);
  // A host that stops reading must not stall tasks: the core retries a full buffer 20 times, so 10 ms
  // per try bounds one write to 0.2 s (default 100 ms: 2 s per line, the task report then tripped the watchdog).
  Serial.setTxTimeoutMs(10);
  setCpuFrequencyMhz(cfg::kCpuMhz);  // power budget; Wi-Fi works at 80 MHz
  delay(700);
  makeDeviceId();
  Serial.println();
  Serial.println("======================================");
  Serial.println(" YACHT MONITOR CENTRAL v" YM_FW_VERSION);
  Serial.println("======================================");
  Serial.printf("Device ID: %s\n", deviceId);
  Serial.println("Short BOOT: access point on | Hold 10 s: factory reset | Serial: 'tasks', 'log', 'flash', 'selftest', 'cloud', 'factoryreset'");
#if YM_PROTOTYPE
  Serial.println("Time commands: 'rtcstatus', 'settime <unix_utc>', 'ntpsync', 'ntpoff', 'ntpon', 'rtctemp', 'rtcprobe <s>'");
  Serial.println("Sensor commands: 'sensors', 'sim on [normal|longrun|faults]', 'sim off', 'zero', 'vcal <ch> <mV>', 'vchan <2-4> on|off [name]', 'sensdefaults', 'profile work|debug', 'summary', 'i2cscan', 'curmon off', 'watermon off'");
  Serial.println("Wi-Fi commands: 'wifiadd <ssid> <pass> [prio]', 'wifidel <n>', 'wifilist', 'wifiscan', 'wificonnect [n]', 'apon', 'apoff', 'appass <pass|\"\">'");
  Serial.println("Server commands: 'cloud', 'cloudclaim <email>', 'cloudunlink'");
#endif

  if (!rtos::configureWatchdog()) Serial.println("WARNING: task watchdog reconfigure failed");
  if (!rtos::createQueues()) fail("queue allocation failed");
  log_task::post(ylog::LogEventInput::make(ylog::EV_BOOT).value((int32_t)esp_reset_reason()));
  if (!storage::begin()) Serial.println("WARNING: storage init incomplete, see above");
  time_svc::begin();  // before the log: the log stamps its own records with it
  if (!log_task::begin((uint32_t)ESP.getEfuseMac())) Serial.println("WARNING: event log unavailable");
  ota::begin();  // after the log: may record that the last update was rolled back
  if (!sensors::begin()) fail("sensor module init failed");
  if (!cloud::begin(deviceId)) Serial.println("WARNING: server sync unavailable");
  web_ui::setDeviceId(deviceId);
  wifi_mgr::beginEarly(deviceId);

  bool ok = rtos::startTask(log_task::taskFn, "t_log", cfg::kStackLog, cfg::kPrioLog) &&
            rtos::startTask(wifi_mgr::taskFn, "t_net", cfg::kStackNet, cfg::kPrioNet) &&
            rtos::startTask(web_ui::taskFn, "t_web", cfg::kStackWeb, cfg::kPrioWeb) &&
            rtos::startTask(io::taskFn, "t_io", cfg::kStackIo, cfg::kPrioIo) &&
            rtos::startTask(sensors::taskFn, "t_sens", cfg::kStackSens, cfg::kPrioSens) &&
            rtos::startTask(cloud::taskFn, "t_sync", cfg::kStackSync, cfg::kPrioSync);
  if (!ok) fail("task creation failed");
  health::begin();
}

void loop() {
  health::tick();
  delay(20);
}
