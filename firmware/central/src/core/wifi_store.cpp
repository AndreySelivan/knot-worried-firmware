#include "wifi_store.h"

#include <string.h>

using ysettings::Key;
using ysettings::WifiSlot;

namespace ywifi {

bool validSsid(const char* ssid) {
  if (!ssid) return false;
  size_t n = strlen(ssid);
  return n >= 1 && n <= 32;
}

bool validPassword(const char* pass) {
  if (!pass) return false;
  size_t n = strlen(pass);
  return n == 0 || (n >= 8 && n <= 63);
}

bool WifiStore::get(uint8_t slot, WifiSlot& out) {
  return slot < kSlots && settings_.getWifiSlot(slot, out) && (out.flags & WifiSlot::kEnabled);
}

uint8_t WifiStore::findBySsid(const char* ssid) {
  WifiSlot w;
  for (uint8_t i = 0; i < kSlots; ++i)
    if (get(i, w) && strcmp(w.ssid, ssid) == 0) return i;
  return kNoSlot;
}

AddResult WifiStore::add(const char* ssid, const char* pass, uint8_t priority, bool hidden, uint8_t* slotOut) {
  if (!validSsid(ssid) || !validPassword(pass)) return AddResult::Invalid;
  uint8_t slot = findBySsid(ssid);
  bool update = slot != kNoSlot;
  WifiSlot w;
  if (update) {
    get(slot, w);
  } else {
    for (uint8_t i = 0; i < kSlots && slot == kNoSlot; ++i)
      if (!get(i, w)) slot = i;
    if (slot == kNoSlot) return AddResult::Full;
    w = WifiSlot();
    strncpy(w.ssid, ssid, sizeof(w.ssid) - 1);
  }
  w.priority = priority;
  w.flags = (uint8_t)(WifiSlot::kEnabled | (hidden ? WifiSlot::kHidden : 0) | (pass[0] ? WifiSlot::kPasswordSet : 0));
  // Password first: a slot never points at a missing password.
  bool ok = pass[0] ? creds_.set(ycred::wifiPass(slot), pass) : creds_.erase(ycred::wifiPass(slot));
  ok = ok && settings_.setWifiSlot(slot, w);
  if (!ok) return AddResult::StoreError;
  if (slotOut) *slotOut = slot;
  return update ? AddResult::Updated : AddResult::Added;
}

bool WifiStore::remove(uint8_t slot) {
  WifiSlot w;
  if (!get(slot, w)) return false;
  bool ok = settings_.eraseWifiSlot(slot);
  creds_.erase(ycred::wifiPass(slot));
  if (last() == slot) settings_.erase(Key::WifiLast);
  return ok;
}

bool WifiStore::setPriority(uint8_t slot, uint8_t priority) {
  WifiSlot w;
  if (!get(slot, w)) return false;
  w.priority = priority;
  return settings_.setWifiSlot(slot, w);
}

size_t WifiStore::loadSaved(SavedNet* out, size_t cap) {
  size_t n = 0;
  WifiSlot w;
  for (uint8_t i = 0; i < kSlots && n < cap; ++i) {
    if (!get(i, w)) continue;
    SavedNet& s = out[n++];
    s.slot = i;
    s.priority = w.priority;
    s.flags = w.flags;
    memcpy(s.ssid, w.ssid, sizeof(s.ssid));
    s.ssid[32] = 0;
    memcpy(s.bssid, w.bssid, sizeof(s.bssid));
  }
  return n;
}

uint8_t WifiStore::count() {
  uint8_t n = 0;
  WifiSlot w;
  for (uint8_t i = 0; i < kSlots; ++i) n += get(i, w) ? 1 : 0;
  return n;
}

bool WifiStore::password(uint8_t slot, char* out, size_t cap) {
  WifiSlot w;
  if (!get(slot, w) || cap == 0) return false;
  if (!(w.flags & WifiSlot::kPasswordSet)) {
    out[0] = 0;
    return true;
  }
  return creds_.get(ycred::wifiPass(slot), out, cap);
}

bool WifiStore::noteConnected(uint8_t slot, int8_t rssi, uint32_t utc) {
  WifiSlot w;
  if (!get(slot, w)) return false;
  bool switched = last() != slot;
  // Flash wear: the slot is rewritten only when the network changed or once a day, not on every
  // reconnect. RSSI alone never causes a write.
  bool stale = utc && (w.lastOkUtc == 0 || utc - w.lastOkUtc >= kNoteEveryS);
  if (!switched && !stale) return true;
  w.lastRssi = rssi;
  if (utc) w.lastOkUtc = utc;
  bool ok = settings_.setWifiSlot(slot, w);
  if (switched) ok = settings_.setNum(Key::WifiLast, slot) && ok;
  return ok;
}

uint8_t WifiStore::last() {
  int32_t v = settings_.getNum(Key::WifiLast);
  WifiSlot w;
  return (v >= 0 && v < kSlots && get((uint8_t)v, w)) ? (uint8_t)v : kNoSlot;
}

}  // namespace ywifi
