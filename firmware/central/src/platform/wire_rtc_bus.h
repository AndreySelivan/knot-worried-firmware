#pragma once
// RtcBus over Arduino Wire (I2C). One device address; shares the bus lock with the sensors.
#include "../core/ds3231.h"

class WireRtcBus : public ytime::RtcBus {
 public:
  WireRtcBus(int sda, int scl, uint32_t hz, uint8_t addr) : sda_(sda), scl_(scl), hz_(hz), addr_(addr) {}
  bool begin();
  bool probe() override;
  bool read(uint8_t reg, uint8_t* buf, size_t n) override;
  bool write(uint8_t reg, const uint8_t* buf, size_t n) override;

 private:
  int sda_, scl_;
  uint32_t hz_;
  uint8_t addr_;
};
