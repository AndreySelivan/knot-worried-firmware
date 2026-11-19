#include "gpio_onewire.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <rom/ets_sys.h>

namespace {
portMUX_TYPE owMux = portMUX_INITIALIZER_UNLOCKED;
}

void GpioOneWire::begin() {
  if (pin_ < 0) return;
  gpio_num_t p = (gpio_num_t)pin_;
  gpio_reset_pin(p);
  gpio_set_direction(p, GPIO_MODE_INPUT_OUTPUT_OD);
  gpio_set_pull_mode(p, GPIO_PULLUP_ONLY);  // weak backup for the external pull-up
  gpio_set_level(p, 1);
}

bool GpioOneWire::reset() {
  if (pin_ < 0) return false;
  gpio_num_t p = (gpio_num_t)pin_;
  if (!gpio_get_level(p)) return false;  // bus held low: shorted or no pull-up
  gpio_set_level(p, 0);
  ets_delay_us(480);
  portENTER_CRITICAL(&owMux);
  gpio_set_level(p, 1);
  ets_delay_us(70);
  bool presence = gpio_get_level(p) == 0;
  portEXIT_CRITICAL(&owMux);
  ets_delay_us(410);
  return presence;
}

void GpioOneWire::writeBit(bool b) {
  if (pin_ < 0) return;
  gpio_num_t p = (gpio_num_t)pin_;
  portENTER_CRITICAL(&owMux);
  gpio_set_level(p, 0);
  ets_delay_us(b ? 6 : 60);
  gpio_set_level(p, 1);
  ets_delay_us(b ? 64 : 10);
  portEXIT_CRITICAL(&owMux);
}

bool GpioOneWire::readBit() {
  if (pin_ < 0) return true;
  gpio_num_t p = (gpio_num_t)pin_;
  portENTER_CRITICAL(&owMux);
  gpio_set_level(p, 0);
  ets_delay_us(3);
  gpio_set_level(p, 1);
  ets_delay_us(10);
  bool v = gpio_get_level(p);
  portEXIT_CRITICAL(&owMux);
  ets_delay_us(53);
  return v;
}

void GpioOneWire::delayMs(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); }
