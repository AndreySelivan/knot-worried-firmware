#pragma once
// Built-in ADC1 for current channel 1 when ADS1115 #2 is absent (decision D66): 6 dB attenuation,
// factory (eFuse) calibration through the core, average of many samples.
#include <stdint.h>

namespace internal_adc {
bool begin(int pin);                  // false if the pin is not usable; prints the calibration scheme
bool readUv(uint16_t samples, int32_t& uv);  // averaged node voltage, microvolts
}  // namespace internal_adc
