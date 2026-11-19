// Debug sketch: scan the I2C bus on GPIO 8 (SDA) / GPIO 9 (SCL) at 100 kHz.
// Expected on a DS3231 module: 0x68 (RTC) and usually 0x57 (AT24C32 EEPROM).
// Repeats every 5 s, so wires can be moved while it runs.

#include <Arduino.h>
#include <Wire.h>

static const int kSda = 8;  // same pins as firmware/central/src/board_pins.h
static const int kScl = 9;
static const uint32_t kI2cHz = 100000;
static const char* kVersion = "1.0.0";

static const char* deviceName(uint8_t addr) {
  switch (addr) {
    case 0x68: return "DS3231 RTC";
    case 0x57: return "AT24C32 EEPROM (DS3231 module)";
    case 0x50: case 0x51: case 0x52: case 0x53:
    case 0x54: case 0x55: case 0x56: return "EEPROM (other address)";
    default: return "unknown";
  }
}

// Idle level with only the module's pull-ups: both lines must read HIGH.
static void printLineLevels() {
  pinMode(kSda, INPUT);
  pinMode(kScl, INPUT);
  delay(2);
  int sda = digitalRead(kSda), scl = digitalRead(kScl);
  Serial.printf("Idle levels (no internal pull-ups): SDA=%s SCL=%s\n", sda ? "HIGH" : "LOW", scl ? "HIGH" : "LOW");
  if (!sda || !scl)
    Serial.println("  -> a LOW line means: module has no power, no pull-up on the module, "
                   "or the wire goes to the wrong pin / is shorted to GND");
}

static void scan() {
  Serial.println("--------------------------------------");
  printLineLevels();
  Wire.begin(kSda, kScl, kI2cHz);
  Wire.setTimeOut(50);
  int found = 0, errors = 0;
  bool rtc = false;
  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    uint8_t rc = Wire.endTransmission();
    if (rc == 0) {
      Serial.printf("  0x%02X  %s\n", addr, deviceName(addr));
      found++;
      if (addr == 0x68) rtc = true;
    } else if (rc != 2) {  // 2 = no ACK on address (nothing there): normal
      errors++;
    }
  }
  Wire.end();
  Serial.printf("Found %d device(s), bus errors %d\n", found, errors);
  if (rtc) {
    Serial.println("RESULT: OK, DS3231 at 0x68");
  } else if (found == 0) {
    Serial.println("RESULT: nothing found. Check: VCC to 3V3 and GND to GND; SDA to GPIO 8, SCL to GPIO 9 "
                   "(try swapping them); wires seated on the right header pins.");
  } else {
    Serial.println("RESULT: devices found but no 0x68. Check that the module is a DS3231 and not swapped "
                   "with another I2C board.");
  }
  if (errors) Serial.println("  -> bus errors usually mean a line is held LOW or SDA/SCL are swapped");
}

void setup() {
  Serial.begin(115200);
  delay(1500);  // let the USB serial port open on the host
  Serial.printf("\nI2C scan v%s | SDA GPIO %d, SCL GPIO %d, %lu Hz\n", kVersion, kSda, kScl, (unsigned long)kI2cHz);
}

void loop() {
  scan();
  delay(5000);
}
