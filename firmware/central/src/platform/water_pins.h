#pragma once
// Water sensor pins (decision D69): two drive pins (output high / low, or input without pulls =
// high impedance) and one ADC1 input at 11 dB with factory calibration.
#include "../core/water.h"

class GpioWaterPins : public ysens::WaterPins {
 public:
  GpioWaterPins(int driveA, int driveB, int sense) : a_(driveA), b_(driveB), s_(sense) {}
  bool begin();  // false if a pin is -1 (no sensor)
  void drive(ysens::Drive a, ysens::Drive b) override;
  void delayUs(uint32_t us) override;
  int32_t senseUv(uint8_t samples) override;

 private:
  int a_, b_, s_;
};
