#include "internal_adc.h"

#include <Arduino.h>
#include <esp_adc/adc_cali.h>

namespace internal_adc {
namespace {
int adcPin = -1;
}

bool begin(int pin) {
  if (pin < 0) return false;
  adcPin = pin;
  analogReadResolution(12);
  analogSetPinAttenuation(pin, ADC_6db);  // about 0..1.75 V on the S3; the node sits at 0.94..1.56 V
  adc_cali_scheme_ver_t scheme = (adc_cali_scheme_ver_t)0;
  bool fitting = adc_cali_check_scheme(&scheme) == ESP_OK && (scheme & ADC_CALI_SCHEME_VER_CURVE_FITTING);
  Serial.printf("[current] built-in ADC on GPIO %d: 6 dB, calibration %s\n", pin,
                fitting ? "eFuse curve fitting" : "NOT available (raw values)");
  return true;
}

bool readUv(uint16_t samples, int32_t& uv) {
  if (adcPin < 0 || !samples) return false;
  uint32_t sum = 0;
  for (uint16_t i = 0; i < samples; ++i) sum += analogReadMilliVolts(adcPin);  // calibrated mV
  uv = (int32_t)((uint64_t)sum * 1000 / samples);
  return true;
}
}  // namespace internal_adc
