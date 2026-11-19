#pragma once
// Wi-Fi decisions without radio (doc section 9): network choice, connection state machine,
// access point policy and AP subnet. The board code feeds inputs and performs the actions.
// Portable: also built by host tests. Times are monotonic milliseconds.
#include <stddef.h>
#include <stdint.h>

#include "wifi_store.h"

namespace ywifi {

// ---------- network choice ----------

struct ScanNet {
  char ssid[33];
  int8_t rssi;
  uint8_t bssid[6];
  uint8_t channel;
};

struct Candidate {
  uint8_t slot;      // kPendingSlot = credentials from the setup page, not saved yet
  uint8_t priority;
  int8_t rssi;       // -127 when not seen in the scan (hidden network tried blind)
  uint8_t channel;   // 0 = any
  uint8_t bssid[6];  // all zero = any access point
  bool seen;
};

constexpr uint8_t kPendingSlot = 254;
constexpr size_t kMaxCandidates = kSlots;

// Saved and enabled networks found in the scan, ordered by priority (0 first), then RSSI.
// A saved BSSID binds the slot to that access point. Hidden-SSID slots that the scan cannot
// name are appended after the seen ones, by priority.
size_t selectCandidates(const SavedNet* saved, size_t nSaved, const ScanNet* scan, size_t nScan,
                        Candidate* out, size_t cap);

// ---------- AP subnet ----------

struct ApSubnet {
  uint32_t ip;    // AP address, host byte order
  uint32_t mask;
};
// 192.168.77.1/24 (default), then 192.168.78.1/24, then 10.177.77.1/24.
constexpr ApSubnet kApSubnets[3] = {{0xC0A84D01u, 0xFFFFFF00u}, {0xC0A84E01u, 0xFFFFFF00u}, {0x0AB14D01u, 0xFFFFFF00u}};
constexpr uint8_t kApSubnetCount = 3;

bool subnetsOverlap(uint32_t a, uint32_t maskA, uint32_t b, uint32_t maskB);
// First subnet that does not overlap the station's network; 0 if the station is down
// or (unlikely) all of them overlap.
uint8_t chooseApSubnet(bool staUp, uint32_t staIp, uint32_t staMask);

// ---------- AP policy ----------

// AP_OFF event values.
constexpr int32_t AP_OFF_IDLE = 1;  // no clients for idle_min with the station connected
constexpr int32_t AP_OFF_USER = 3;  // page or serial command (2 and 4 were the removed modes)

enum class ApRequest : uint8_t { On, Off };
enum class ApRefusal : uint8_t { None, NoStation };

struct ApDecision {
  bool change;
  bool on;
  int32_t offReason;  // when turning off
};

// One behaviour (DESIGN_NOTES.md spec section 5): on at first start, with no saved networks, when nothing
// connects, or on request (BOOT, page); off when the station is connected and no client has used
// the AP for idle_min minutes, or on request with the station connected. Never off without a station.
class ApPolicy {
 public:
  void configure(uint32_t idleMin);
  // On: also restarts the idle period. Off: refused without a station (no way back in).
  ApRefusal request(ApRequest r, bool staConnected, uint64_t nowMs);
  // Every tick. needSetup: no saved networks, or none of them connected in the last round.
  ApDecision update(uint64_t nowMs, bool staConnected, uint16_t clients, bool needSetup);

  bool wantOn() const { return want_; }
  // Seconds until the AP turns itself off with no further activity; -1 = it will not.
  int32_t secondsToOff(uint64_t nowMs, bool staConnected) const;

 private:
  void turnOn(uint64_t nowMs);
  void turnOff(int32_t reason);
  uint32_t idleMs_ = 15 * 60000u;
  bool want_ = false;
  bool changed_ = false;
  int32_t reason_ = 0;
  uint64_t idleRefMs_ = 0;
};

// ---------- connection state machine ----------

enum class NetState : uint8_t { Idle, BootLast, Scanning, Trying, Connected, Retrying, Waiting };
const char* netStateName(NetState s);

struct FsmTimings {
  uint32_t bootLastMs = 8000;    // first attempt with the last good network
  uint32_t attemptMs = 10000;    // each candidate
  uint32_t scanTimeoutMs = 15000;
  uint32_t rescanMs = 60000;     // when nothing connected
  uint8_t quickRetries = 3;      // same network after a loss, before a new scan
};

// Actions the state machine asks the board to perform.
class WifiDriver {
 public:
  virtual ~WifiDriver() = default;
  virtual void startScan() = 0;
  virtual void connect(const Candidate& c) = 0;  // password looked up by the driver
  virtual void disconnect() = 0;
};

class WifiFsm {
 public:
  explicit WifiFsm(WifiDriver& d, FsmTimings t = FsmTimings()) : drv_(d), t_(t) {}

  void begin(const SavedNet* saved, size_t n, uint8_t lastSlot, uint64_t nowMs);
  // Saved list changed (add, delete, forget all).
  void setSaved(const SavedNet* saved, size_t n, uint64_t nowMs);
  void tick(uint64_t nowMs);
  void onScanDone(const ScanNet* r, size_t n, uint64_t nowMs);
  void onConnected(uint64_t nowMs);
  void onLinkLost(uint64_t nowMs);
  void onAttemptFailed(uint64_t nowMs);  // explicit failure: wrong password, SSID not found
  void connectNow(uint8_t slot, uint64_t nowMs);  // kNoSlot = run the full selection
  void connectPending(uint64_t nowMs);            // setup page credentials held by the driver
  // After a pending (setup page) connection succeeded and the driver saved it: its slot number.
  void adoptSlot(uint8_t slot) {
    if (cur_.slot == kPendingSlot) cur_.slot = slot;
  }

  NetState state() const { return state_; }
  const Candidate& current() const { return cur_; }
  bool needSetup() const { return state_ == NetState::Idle || state_ == NetState::Waiting; }
  uint8_t retries() const { return retries_; }

 private:
  bool findSaved(uint8_t slot, SavedNet& out) const;
  Candidate blind(const SavedNet& s) const;
  void scan(uint64_t nowMs);
  void attempt(const Candidate& c, NetState st, uint32_t timeoutMs, uint64_t nowMs);
  void failed(uint64_t nowMs);
  void waitRound(uint64_t nowMs);

  WifiDriver& drv_;
  FsmTimings t_;
  SavedNet saved_[kSlots] = {};
  size_t nSaved_ = 0;
  Candidate cand_[kMaxCandidates] = {};
  size_t nCand_ = 0;
  size_t idx_ = 0;
  Candidate cur_ = {};
  NetState state_ = NetState::Idle;
  uint64_t deadlineMs_ = 0;
  uint8_t retries_ = 0;
  bool forced_ = false;  // current attempt is a single forced one
};

}  // namespace ywifi
