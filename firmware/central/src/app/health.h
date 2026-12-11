#pragma once
// Supervisor running in Arduino's loopTask: task report, restart requests.

#include <Arduino.h>
#include <stdint.h>

namespace health {

void begin();   // in setup(), after all tasks have started
void tick();    // from loop()
void requestRestart(const char* reason);
// Longest gap between two supervisor ticks since the last reset (watchdog margin; OTA transfers report it).
uint32_t loopGapMaxMs(bool reset);
// Erases Wi-Fi networks, AP password and the server binding, keeps the log and the device identity,
// then restarts (FIRMWARE_ARCHITECTURE.md section 12). source: 1 BOOT button, 3 page, 4 serial.
void factoryReset(int32_t source);  // any task; supervisor flushes the log first
// Core dump found at this start (D114), for the Update screen; "" = none. The dump itself is erased after reading.
String lastCrash();

}  // namespace health
