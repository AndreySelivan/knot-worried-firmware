#include "wifi_logic.h"

#include <string.h>

using ysettings::WifiSlot;

namespace ywifi {

// ---------- network choice ----------

static bool anyBssid(const uint8_t b[6]) {
  for (int i = 0; i < 6; ++i)
    if (b[i]) return false;
  return true;
}

static bool before(const Candidate& a, const Candidate& b) {
  if (a.seen != b.seen) return a.seen;  // seen networks first, hidden blind tries last
  if (a.priority != b.priority) return a.priority < b.priority;
  if (a.rssi != b.rssi) return a.rssi > b.rssi;
  return a.slot < b.slot;
}

size_t selectCandidates(const SavedNet* saved, size_t nSaved, const ScanNet* scan, size_t nScan,
                        Candidate* out, size_t cap) {
  size_t n = 0;
  for (size_t i = 0; i < nSaved && n < cap; ++i) {
    const SavedNet& s = saved[i];
    if (!(s.flags & WifiSlot::kEnabled)) continue;
    const ScanNet* best = nullptr;
    for (size_t j = 0; j < nScan; ++j) {
      const ScanNet& r = scan[j];
      if (strcmp(r.ssid, s.ssid) != 0) continue;
      if (!anyBssid(s.bssid) && memcmp(r.bssid, s.bssid, 6) != 0) continue;
      if (!best || r.rssi > best->rssi) best = &r;
    }
    Candidate c = {};
    c.slot = s.slot;
    c.priority = s.priority;
    if (best) {
      c.seen = true;
      c.rssi = best->rssi;
      c.channel = best->channel;
      memcpy(c.bssid, best->bssid, 6);  // join the strongest matching access point
    } else if (s.flags & WifiSlot::kHidden) {
      c.seen = false;
      c.rssi = -127;
      memcpy(c.bssid, s.bssid, 6);
    } else {
      continue;
    }
    out[n++] = c;
  }
  for (size_t i = 1; i < n; ++i) {  // insertion sort: at most 20 items
    Candidate c = out[i];
    size_t j = i;
    while (j > 0 && before(c, out[j - 1])) {
      out[j] = out[j - 1];
      --j;
    }
    out[j] = c;
  }
  return n;
}

// ---------- AP subnet ----------

bool subnetsOverlap(uint32_t a, uint32_t maskA, uint32_t b, uint32_t maskB) {
  uint32_t m = maskA & maskB;  // the wider network decides
  return ((a ^ b) & m) == 0;
}

uint8_t chooseApSubnet(bool staUp, uint32_t staIp, uint32_t staMask) {
  if (!staUp || !staIp) return 0;
  for (uint8_t i = 0; i < kApSubnetCount; ++i)
    if (!subnetsOverlap(kApSubnets[i].ip, kApSubnets[i].mask, staIp, staMask)) return i;
  return 0;
}

// ---------- AP policy ----------

void ApPolicy::turnOn(uint64_t nowMs) {
  if (!want_) {
    want_ = true;
    changed_ = true;
    reason_ = 0;
  }
  idleRefMs_ = nowMs;
}

void ApPolicy::turnOff(int32_t reason) {
  if (!want_) return;
  want_ = false;
  changed_ = true;
  reason_ = reason;
}

void ApPolicy::configure(uint32_t idleMin) { idleMs_ = (idleMin ? idleMin : 1) * 60000u; }

ApRefusal ApPolicy::request(ApRequest r, bool staConnected, uint64_t nowMs) {
  if (r == ApRequest::On) {
    turnOn(nowMs);  // pressing again gives a fresh idle period
    return ApRefusal::None;
  }
  if (!staConnected) return ApRefusal::NoStation;
  turnOff(AP_OFF_USER);
  return ApRefusal::None;
}

ApDecision ApPolicy::update(uint64_t nowMs, bool staConnected, uint16_t clients, bool needSetup) {
  if (!want_ && needSetup) {
    turnOn(nowMs);
  } else if (want_) {
    if (!staConnected || clients > 0) idleRefMs_ = nowMs;  // idle time counts only with the station up
    if (staConnected && nowMs - idleRefMs_ >= idleMs_) turnOff(AP_OFF_IDLE);
  }
  ApDecision d = {changed_, want_, want_ ? 0 : reason_};
  changed_ = false;
  return d;
}

int32_t ApPolicy::secondsToOff(uint64_t nowMs, bool staConnected) const {
  if (!want_ || !staConnected) return -1;
  uint64_t idle = nowMs - idleRefMs_ < idleMs_ ? nowMs - idleRefMs_ : idleMs_;
  return (int32_t)((idleMs_ - idle) / 1000);
}

// ---------- connection state machine ----------

const char* netStateName(NetState s) {
  switch (s) {
    case NetState::Idle: return "idle (no saved networks)";
    case NetState::BootLast: return "trying last network";
    case NetState::Scanning: return "scanning";
    case NetState::Trying: return "trying";
    case NetState::Connected: return "connected";
    case NetState::Retrying: return "retrying after loss";
    case NetState::Waiting: return "waiting (no network connected)";
  }
  return "?";
}

bool WifiFsm::findSaved(uint8_t slot, SavedNet& out) const {
  for (size_t i = 0; i < nSaved_; ++i)
    if (saved_[i].slot == slot) {
      out = saved_[i];
      return true;
    }
  return false;
}

Candidate WifiFsm::blind(const SavedNet& s) const {
  Candidate c = {};
  c.slot = s.slot;
  c.priority = s.priority;
  c.rssi = -127;
  memcpy(c.bssid, s.bssid, 6);
  return c;
}

void WifiFsm::scan(uint64_t nowMs) {
  state_ = NetState::Scanning;
  deadlineMs_ = nowMs + t_.scanTimeoutMs;
  drv_.startScan();
}

void WifiFsm::attempt(const Candidate& c, NetState st, uint32_t timeoutMs, uint64_t nowMs) {
  cur_ = c;
  state_ = st;
  deadlineMs_ = nowMs + timeoutMs;
  drv_.connect(c);
}

void WifiFsm::waitRound(uint64_t nowMs) {
  state_ = nSaved_ ? NetState::Waiting : NetState::Idle;
  deadlineMs_ = nowMs + t_.rescanMs;
}

void WifiFsm::begin(const SavedNet* saved, size_t n, uint8_t lastSlot, uint64_t nowMs) {
  nSaved_ = 0;
  for (size_t i = 0; i < n && i < kSlots; ++i)
    if (saved[i].flags & WifiSlot::kEnabled) saved_[nSaved_++] = saved[i];
  SavedNet s;
  if (!nSaved_) waitRound(nowMs);
  else if (findSaved(lastSlot, s)) attempt(blind(s), NetState::BootLast, t_.bootLastMs, nowMs);
  else scan(nowMs);
}

void WifiFsm::setSaved(const SavedNet* saved, size_t n, uint64_t nowMs) {
  nSaved_ = 0;
  for (size_t i = 0; i < n && i < kSlots; ++i)
    if (saved[i].flags & WifiSlot::kEnabled) saved_[nSaved_++] = saved[i];
  SavedNet s;
  bool busy = state_ == NetState::Connected || state_ == NetState::BootLast || state_ == NetState::Trying ||
              state_ == NetState::Retrying;
  if (busy && cur_.slot != kPendingSlot && !findSaved(cur_.slot, s)) {  // its network was deleted
    drv_.disconnect();
    if (nSaved_) scan(nowMs);
    else waitRound(nowMs);
    return;
  }
  if (!nSaved_ && state_ != NetState::Connected) {
    if (state_ == NetState::Scanning) drv_.disconnect();
    waitRound(nowMs);
  } else if (nSaved_ && (state_ == NetState::Idle || state_ == NetState::Waiting)) {
    scan(nowMs);  // a network was added: try it now
  }
}

void WifiFsm::tick(uint64_t nowMs) {
  if ((int64_t)(nowMs - deadlineMs_) < 0) return;
  switch (state_) {
    case NetState::BootLast:
    case NetState::Trying:
    case NetState::Retrying:
      failed(nowMs);
      break;
    case NetState::Scanning:
      waitRound(nowMs);  // no scan result in time
      break;
    case NetState::Waiting:
      scan(nowMs);
      break;
    case NetState::Idle:
    case NetState::Connected:
      break;
  }
}

void WifiFsm::failed(uint64_t nowMs) {
  drv_.disconnect();
  switch (state_) {
    case NetState::Trying:
      if (forced_) {  // a single forced attempt (setup page, `wificonnect <n>`): back to normal selection
        forced_ = false;
        if (nSaved_) scan(nowMs);
        else waitRound(nowMs);
      } else if (idx_ + 1 < nCand_) {
        ++idx_;
        attempt(cand_[idx_], NetState::Trying, t_.attemptMs, nowMs);
      } else {
        waitRound(nowMs);  // nothing in this round connected
      }
      break;
    case NetState::Retrying:
      if (retries_ < t_.quickRetries) {
        ++retries_;
        attempt(cur_, NetState::Retrying, t_.attemptMs, nowMs);
      } else {
        scan(nowMs);
      }
      break;
    case NetState::BootLast:
      scan(nowMs);
      break;
    default:
      break;
  }
}

void WifiFsm::onScanDone(const ScanNet* r, size_t n, uint64_t nowMs) {
  if (state_ != NetState::Scanning) return;
  forced_ = false;
  nCand_ = selectCandidates(saved_, nSaved_, r, n, cand_, kMaxCandidates);
  idx_ = 0;
  if (!nCand_) {
    waitRound(nowMs);
    return;
  }
  attempt(cand_[0], NetState::Trying, t_.attemptMs, nowMs);
}

void WifiFsm::onConnected(uint64_t nowMs) {
  (void)nowMs;
  if (state_ == NetState::BootLast || state_ == NetState::Trying || state_ == NetState::Retrying) {
    state_ = NetState::Connected;
    retries_ = 0;
    forced_ = false;
  }
}

void WifiFsm::onLinkLost(uint64_t nowMs) {
  if (state_ != NetState::Connected) return;
  retries_ = 1;
  attempt(cur_, NetState::Retrying, t_.attemptMs, nowMs);
}

void WifiFsm::onAttemptFailed(uint64_t nowMs) {
  if (state_ == NetState::BootLast || state_ == NetState::Trying || state_ == NetState::Retrying) failed(nowMs);
}

void WifiFsm::connectNow(uint8_t slot, uint64_t nowMs) {
  SavedNet s;
  if (state_ == NetState::Connected || state_ == NetState::BootLast || state_ == NetState::Trying ||
      state_ == NetState::Retrying)
    drv_.disconnect();
  if (slot != kNoSlot && findSaved(slot, s)) {
    forced_ = true;
    nCand_ = 1;
    cand_[0] = blind(s);
    idx_ = 0;
    attempt(cand_[0], NetState::Trying, t_.attemptMs, nowMs);
  } else if (nSaved_) {
    scan(nowMs);
  } else {
    waitRound(nowMs);
  }
}

void WifiFsm::connectPending(uint64_t nowMs) {
  if (state_ == NetState::Connected || state_ == NetState::BootLast || state_ == NetState::Trying ||
      state_ == NetState::Retrying)
    drv_.disconnect();
  Candidate c = {};
  c.slot = kPendingSlot;
  c.rssi = -127;
  forced_ = true;
  nCand_ = 0;
  idx_ = 0;
  attempt(c, NetState::Trying, t_.attemptMs, nowMs);
}

}  // namespace ywifi
