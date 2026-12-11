#include "channel_store.h"

namespace ysens {

using ysettings::Key;

bool ChannelStore::saveChannels(const ChannelConfig& c) {
  if (sim_) return true;
  uint8_t b[ChannelConfig::kPackedSize];
  c.pack(b);
  uint8_t b2[ChannelConfig::kPacked2Size];
  c.pack2(b2);
  uint8_t b3[ChannelConfig::kPacked3Size];
  c.pack3(b3);
  return s_.setBlob(Key::ChannelCfg, b, sizeof(b)) && s_.setBlob(Key::ChannelCfg2, b2, sizeof(b2)) &&
         s_.setBlob(Key::ChannelCfg3, b3, sizeof(b3));
}

bool ChannelStore::saveSensor(const SensorConfig& c) {
  if (sim_) return true;
  uint8_t b[SensorConfig::kPackedSize];
  c.pack(b);
  return s_.setBlob(Key::SensorCfg, b, sizeof(b));
}

bool ChannelStore::saveLabels(const ChannelLabels& l) {
  if (sim_) return true;
  static uint8_t b[ChannelLabels::kWordsBlobMax];  // the caller serialises
  size_t n = l.packNames(b);
  if (!s_.setBlob(Key::ChannelNames2, b, n)) return false;
  n = l.packWords(b);
  return s_.setBlob(Key::ChannelWords, b, n);
}

bool ChannelStore::saveOldNames(const ChannelNames& n) {
  if (sim_) return true;
  uint8_t b[ChannelNames::kPackedSize];
  n.pack(b);
  return s_.setBlob(Key::ChannelNames, b, sizeof(b));
}

ChannelLoad ChannelStore::loadChannels(const SensorConfig& conf, uint8_t romMask, ChannelConfig& out) {
  static uint8_t cb[ChannelConfig::kPackedSize + 1], cb2[ChannelConfig::kPacked2Size + 1],
      cb3[ChannelConfig::kPacked3Size + 1];  // start only
  size_t n1 = sizeof(cb), n2 = sizeof(cb2), n3 = sizeof(cb3);
  bool h1 = s_.getBlob(Key::ChannelCfg, cb, n1);
  bool h2 = s_.getBlob(Key::ChannelCfg2, cb2, n2);
  bool h3 = s_.getBlob(Key::ChannelCfg3, cb3, n3);
  return ysens::loadChannels(conf, h1 ? cb : nullptr, n1, h2 ? cb2 : nullptr, n2, h3 ? cb3 : nullptr, n3, romMask, out);
}

ChannelStore::LabelLoad ChannelStore::loadLabels(const char (*v5Names)[kNameLen + 1], ChannelNames& names,
                                                 ChannelLabels& labels) {
  LabelLoad r;
  static uint8_t b[ChannelLabels::kWordsBlobMax + 1];  // start only
  size_t n = ChannelNames::kPackedSize + 1;
  if (s_.getBlob(Key::ChannelNames, b, n) && !names.unpack(b, n)) r.oldBad = true;
  n = sizeof(b);
  if (s_.getBlob(Key::ChannelNames2, b, n) && !labels.unpackNames(b, n)) r.namesBad = true;
  n = sizeof(b);
  if (s_.getBlob(Key::ChannelWords, b, n) && !labels.unpackWords(b, n)) r.wordsBad = true;
  if (labels.takeOldNames(names, v5Names)) {
    r.tookOld = true;
    r.saved = saveLabels(labels);
  }
  return r;
}

}  // namespace ysens
