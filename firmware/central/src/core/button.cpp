#include "button.h"

namespace yio {

ButtonEvent Button::update(bool pressed, uint64_t now) {
  if (pressed != raw_) {
    raw_ = pressed;
    rawSinceMs_ = now;
  }
  bool stable = now - rawSinceMs_ >= t_.debounceMs;
  if (stable && raw_ != down_) {
    down_ = raw_;
    if (down_) {
      downSinceMs_ = rawSinceMs_;
      warned_ = reset_ = false;
    } else {
      uint64_t held = rawSinceMs_ - downSinceMs_;
      if (!warned_ && !reset_ && held < t_.shortMaxMs) return ButtonEvent::ShortPress;
    }
  }
  if (down_) {
    uint64_t held = now - downSinceMs_;
    if (!reset_ && held >= t_.resetMs) {
      reset_ = true;
      return ButtonEvent::FactoryReset;
    }
    if (!warned_ && held >= t_.warnMs) {
      warned_ = true;
      return ButtonEvent::HoldWarning;
    }
  }
  return ButtonEvent::None;
}

}  // namespace yio
