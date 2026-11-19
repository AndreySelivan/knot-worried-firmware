#pragma once
// Saved Wi-Fi networks (doc section 9): up to 20 slots in nvs (ym-wifi/w00..w19, no passwords),
// password of slot N in nvs_sec via cred_store (wp<N>). Portable: also built by host tests.
#include <stddef.h>
#include <stdint.h>

#include "cred_store.h"
#include "settings.h"

namespace ywifi {

constexpr uint8_t kSlots = ysettings::kMaxWifi;  // 20
constexpr uint8_t kNoSlot = 255;
constexpr uint8_t kDefaultPriority = 10;         // 0 = highest
constexpr uint32_t kNoteEveryS = 86400;          // last_ok_utc / last_rssi refreshed at most daily

// What the selection logic needs about a saved network (no password).
struct SavedNet {
  uint8_t slot;
  uint8_t priority;
  uint8_t flags;  // WifiSlot::kEnabled / kHidden / kPasswordSet
  char ssid[33];
  uint8_t bssid[6];
};

enum class AddResult : uint8_t { Added, Updated, Full, Invalid, StoreError };

bool validSsid(const char* ssid);      // 1..32 bytes
bool validPassword(const char* pass);  // empty (open network) or 8..63 characters

class WifiStore {
 public:
  WifiStore(ysettings::Settings& s, ycred::CredStore& c) : settings_(s), creds_(c) {}

  // Same SSID updates that slot (password, priority); otherwise the first free slot.
  AddResult add(const char* ssid, const char* pass, uint8_t priority, bool hidden, uint8_t* slotOut = nullptr);
  bool remove(uint8_t slot);
  bool setPriority(uint8_t slot, uint8_t priority);  // password untouched
  bool get(uint8_t slot, ysettings::WifiSlot& out);
  uint8_t findBySsid(const char* ssid);
  size_t loadSaved(SavedNet* out, size_t cap);  // enabled slots, by slot number
  uint8_t count();
  // Password into the caller's buffer; the caller wipes it. Open network: true with "".
  bool password(uint8_t slot, char* out, size_t cap);
  // After a successful connection: last good slot, RSSI, time (0 = unknown, kept as is).
  // Writes only when the network changed or the stored time is a day old (flash wear).
  bool noteConnected(uint8_t slot, int8_t rssi, uint32_t utc);
  uint8_t last();  // kNoSlot if none

 private:
  ysettings::Settings& settings_;
  ycred::CredStore& creds_;
};

}  // namespace ywifi
