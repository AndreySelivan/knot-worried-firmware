#pragma once
// One "chd" entry from the board's settings (D108, D111): id, type, journal source, Priority, normal range, shunt,
// pump thresholds, show, name and words. The value and the out-of-norm bit are filled by the caller. Portable.
#include "channels.h"
#include "sensor_config.h"
#include "sync_client.h"

namespace ysens {

// labels nullptr: no names, no words. internalAdc: the channel is read by the built-in ADC now (its own pump
// thresholds, D66).
void describeChannel(ChanId id, const SensorConfig& c, const ChannelConfig& cc, const ChannelLabels* labels,
                     bool v1Ina, bool internalAdc, ysync::ChannelEntry& e);

}  // namespace ysens
