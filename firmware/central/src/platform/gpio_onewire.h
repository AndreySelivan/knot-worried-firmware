#pragma once
// 1-Wire bit slots bit-banged on one GPIO (open drain, external 4.7 kOhm pull-up).
// Each slot runs with interrupts off on this core (at most ~70 us).
#include "../core/onewire.h"

class GpioOneWire : public ysens::OneWireBits {
 public:
  explicit GpioOneWire(int pin) : pin_(pin) {}
  void begin();
  bool reset() override;
  void writeBit(bool b) override;
  bool readBit() override;
  void delayMs(uint32_t ms) override;

 private:
  int pin_;
};
