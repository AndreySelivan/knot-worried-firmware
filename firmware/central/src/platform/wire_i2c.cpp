#include "wire_i2c.h"

#include <Arduino.h>
#include <Wire.h>
#include <freertos/semphr.h>

namespace {
SemaphoreHandle_t mtx = nullptr;
bool started = false;
}  // namespace

namespace wire_i2c {
bool begin(int sda, int scl, uint32_t hz) {
  if (!mtx) mtx = xSemaphoreCreateRecursiveMutex();
  if (started) return true;
  I2cLock l;
  if (!Wire.begin(sda, scl, hz)) return false;
  Wire.setTimeOut(50);  // ms; a pulled wire must not stall a task
  started = true;
  return true;
}
}  // namespace wire_i2c

I2cLock::I2cLock() {
  if (mtx) xSemaphoreTakeRecursive(mtx, portMAX_DELAY);
}
I2cLock::~I2cLock() {
  if (mtx) xSemaphoreGiveRecursive(mtx);
}

bool WireI2c::probe(uint8_t addr) {
  I2cLock l;
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

bool WireI2c::write(uint8_t addr, const uint8_t* buf, size_t n) {
  I2cLock l;
  Wire.beginTransmission(addr);
  Wire.write(buf, n);
  return Wire.endTransmission() == 0;
}

bool WireI2c::read(uint8_t addr, uint8_t* buf, size_t n) {
  I2cLock l;
  if (Wire.requestFrom(addr, n) != n) return false;
  for (size_t i = 0; i < n; ++i) buf[i] = (uint8_t)Wire.read();
  return true;
}

void WireI2c::delayMs(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); }
