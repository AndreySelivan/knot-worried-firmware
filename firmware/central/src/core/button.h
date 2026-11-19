#pragma once
// BOOT button gestures (FIRMWARE_ARCHITECTURE.md section 12): short press (< 1 s) turns the access
// point on; holding shows a warning at 3 s and triggers a factory reset at 10 s. Debounced. Portable.
#include <stdint.h>

namespace yio {

enum class ButtonEvent : uint8_t { None, ShortPress, HoldWarning, FactoryReset };

struct ButtonTimings {
  uint32_t debounceMs = 40;
  uint32_t shortMaxMs = 1000;
  uint32_t warnMs = 3000;
  uint32_t resetMs = 10000;
};

class Button {
 public:
  explicit Button(ButtonTimings t = ButtonTimings()) : t_(t) {}
  // Call every few ms with the raw level (true = pressed). At most one event per call.
  ButtonEvent update(bool pressed, uint64_t nowMs);
  bool held() const { return down_; }

 private:
  ButtonTimings t_;
  bool raw_ = false, down_ = false;
  uint64_t rawSinceMs_ = 0, downSinceMs_ = 0;
  bool warned_ = false, reset_ = false;
};

}  // namespace yio
