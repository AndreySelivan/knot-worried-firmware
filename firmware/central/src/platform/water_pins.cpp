#include "water_pins.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <rom/ets_sys.h>

namespace {
void set(int pin, ysens::Drive d) {
  gpio_num_t p = (gpio_num_t)pin;
  if (d == ysens::Drive::Off) {
    gpio_set_direction(p, GPIO_MODE_INPUT);
    gpio_set_pull_mode(p, GPIO_FLOATING);
    return;
  }
  gpio_set_level(p, d == ysens::Drive::High ? 1 : 0);  // level first: no glitch when it becomes an output
  gpio_set_direction(p, GPIO_MODE_OUTPUT);
}
}  // namespace

bool GpioWaterPins::begin() {
  if (a_ < 0 || b_ < 0 || s_ < 0) return false;
  gpio_reset_pin((gpio_num_t)a_);
  gpio_reset_pin((gpio_num_t)b_);
  set(a_, ysens::Drive::Off);
  set(b_, ysens::Drive::Off);
  pinMode(s_, INPUT);  // no pull-up / pull-down
  analogSetPinAttenuation(s_, ADC_11db);
  return true;
}

void GpioWaterPins::drive(ysens::Drive a, ysens::Drive b) {
  // Switch the high side off before the other pin goes high, so the two never fight.
  if (a != ysens::Drive::High) set(a_, a);
  if (b != ysens::Drive::High) set(b_, b);
  if (a == ysens::Drive::High) set(a_, a);
  if (b == ysens::Drive::High) set(b_, b);
}

void GpioWaterPins::delayUs(uint32_t us) { ets_delay_us(us); }

int32_t GpioWaterPins::senseUv(uint8_t samples) {
  uint32_t sum = 0;
  for (uint8_t i = 0; i < samples; ++i) sum += analogReadMilliVolts(s_);
  return samples ? (int32_t)((uint64_t)sum * 1000 / samples) : 0;
}
