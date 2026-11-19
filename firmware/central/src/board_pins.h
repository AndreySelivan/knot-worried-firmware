#pragma once
// All GPIO numbers live here and nowhere else (FIRMWARE_ARCHITECTURE.md section 3).
// -1 = not fitted / disabled.
//
// Do not use: GPIO 26-32 (flash), 33-37 (octal PSRAM on N16R8),
// strapping pins 3, 45, 46, and GPIO 0 for anything but BOOT.

namespace pins {

constexpr int kBootButton = 0;     // strapping pin: long presses only while running
constexpr int kI2cSda = 8;         // DS3231, ADS1115 x2, SHT (FIRMWARE_ARCHITECTURE.md section 3)
constexpr int kI2cScl = 9;
constexpr int kOneWire = 4;        // DS18B20, external 4.7 kOhm pull-up (ONEWIRE_PIN)
constexpr int kCurrentAdc = 1;     // built-in ADC1 channel 0 for current channel 1 (CURRENT_ADC_PIN), via 1:2 divider
// Bilge water sensor (D69): GPIO 6 -> 10 k -> node -> electrode 1; node -> 1 k -> GPIO 2 (ADC1 ch 1);
// GPIO 7 -> 1 k -> electrode 2. -1 = no sensor.
constexpr int kWaterDriveA = 6;
constexpr int kWaterDriveB = 7;
constexpr int kWaterSense = 2;
constexpr int kSensorPower = -1;   // current sensor power switch (SENSOR_PWR_PIN, was GPIO 5): not fitted, sensor always powered

}  // namespace pins
