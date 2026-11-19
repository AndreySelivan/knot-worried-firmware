#include "io.h"

#include <Arduino.h>

#include "../board_pins.h"
#include "../core/button.h"
#include "health.h"
#include "rtos.h"
#include "wifi_mgr.h"

namespace io {

// BOOT button (FIRMWARE_ARCHITECTURE.md section 12). Long holds work only while running:
// GPIO 0 held at power-on starts the ROM bootloader instead.
void taskFn(void*) {
  rtos::watchdogSubscribe();
  pinMode(pins::kBootButton, INPUT_PULLUP);
  yio::Button button;
  for (;;) {
    rtos::watchdogFeed();
    switch (button.update(digitalRead(pins::kBootButton) == LOW, millis())) {
      case yio::ButtonEvent::ShortPress: {
        Serial.println("[button] short press: access point on");
        NetCmd c = {};
        c.type = NetCmdType::ApStart;
        wifi_mgr::post(c);
        break;
      }
      case yio::ButtonEvent::HoldWarning:
        Serial.println("[button] keep holding BOOT for 10 s to factory reset (Wi-Fi networks, AP password, server binding)");
        break;
      case yio::ButtonEvent::FactoryReset:
        Serial.println("[button] BOOT held 10 s: factory reset");
        health::factoryReset(1);
        break;
      default:
        break;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

}  // namespace io
