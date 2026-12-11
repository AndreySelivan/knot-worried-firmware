#pragma once
// Channel settings in ym-sens: the v5 block, ch (D108), ch2 (D109), ch3, nm2, words (D111) and the old names.
// In simulation (D62) nothing is written: every save answers true and the memory stays as it was, so changes
// last until the simulation ends. Not thread-safe: the caller serialises (sensors.cpp: t_sens, or namesMtx
// for labels and names).
#include <stddef.h>
#include <stdint.h>

#include <atomic>

#include "channels.h"
#include "sensor_config.h"
#include "settings.h"

namespace ysens {

class ChannelStore {
 public:
  explicit ChannelStore(ysettings::Settings& s) : s_(s) {}

  void setSim(bool on) { sim_ = on; }
  bool sim() const { return sim_; }

  // ch, ch2 and ch3 (the two older blocks stay for a rollback to 3.5.x).
  bool saveChannels(const ChannelConfig& c);
  // The v5 block.
  bool saveSensor(const SensorConfig& c);
  // nm2 and words.
  bool saveLabels(const ChannelLabels& l);
  // ym-sens/names (20 bytes, 3.5.x).
  bool saveOldNames(const ChannelNames& n);

  // Start: reads ch, ch2, ch3 and runs loadChannels (sensor_config.h). Writes nothing itself.
  ChannelLoad loadChannels(const SensorConfig& conf, uint8_t romMask, ChannelConfig& out);

  struct LabelLoad {
    bool oldBad = false;    // ym-sens/names unreadable
    bool namesBad = false;  // nm2 unreadable
    bool wordsBad = false;  // words unreadable
    bool tookOld = false;   // names changed by 3.5.x after a rollback: taken (D111 section 13.4)
    bool saved = true;      // false: those names could not be written back
  };
  // Start: old names, nm2 and words; a name changed by 3.5.x wins and is written back (not in simulation).
  LabelLoad loadLabels(const char (*v5Names)[kNameLen + 1], ChannelNames& names, ChannelLabels& labels);

 private:
  ysettings::Settings& s_;
  std::atomic<bool> sim_{false};  // set by t_sens, read by t_web too
};

}  // namespace ysens
