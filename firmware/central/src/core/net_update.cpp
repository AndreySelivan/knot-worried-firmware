#include "net_update.h"

#include <stdio.h>
#include <string.h>

#include "log_types.h"

namespace yota {
namespace {

const char* kNs = "ym-ota";
const char* kStKey = "st";         // u8 State (never Downloading)
const char* kStVerKey = "st_ver";  // str
const char* kStRsnKey = "st_rsn";  // u32 (reason as i32)
const char* kBadKey = "bad";       // str "3.5.1,3.5.2", oldest first
const char* kFailVerKey = "fail_ver";
const char* kFailNKey = "fail_n";
const char* kNetVerKey = "net_ver";  // installed from the server, result not known yet
const char* kTryVerKey = "try_ver";  // a download of this version was started ...
const char* kTryNKey = "try_n";      // ... this many times without an outcome in the same run (D96)
const char* kRepNKey = "rep_n";      // u8: accepted heartbeats that carried the current state (D98)
const char* kRepTKey = "rep_t";      // u32: server time of the first of them
const char* kRepAckKey = "rep_ack";  // u8: 0 open, 1 acknowledged (ota_ack), 2 closed after 24 h
const char* kRepForKey = "rep_for";  // str "state/version/reason" the counters belong to

void copy(char* out, size_t cap, const char* s) { snprintf(out, cap, "%s", s ? s : ""); }

int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool pathChars(const char* p) {
  if (p[0] != '/' || strstr(p, "..") || strstr(p, "//")) return false;
  for (; *p; ++p) {
    char c = *p;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("/._-~", c)))
      return false;
  }
  return true;
}

}  // namespace

bool parseOffer(const std::string& j, Offer& o) {
  o = Offer();
  size_t k = j.find("\"update\"");
  if (k == std::string::npos) return false;
  size_t open = j.find('{', k);
  size_t colon = j.find(':', k);
  if (open == std::string::npos || colon == std::string::npos || colon > open) return false;
  for (size_t i = colon + 1; i < open; ++i)
    if (j[i] != ' ' && j[i] != '\t' && j[i] != '\r' && j[i] != '\n') return false;  // "update": null, ...
  size_t close = j.find('}', open);
  if (close == std::string::npos) return false;
  std::string u = j.substr(open, close - open + 1);
  o.present = true;
  ysync::jsonBool(u, "available", o.available);
  ysync::jsonBool(u, "allowed", o.allowed);
  std::string s;
  if (ysync::jsonString(u, "version", s)) copy(o.version, sizeof(o.version), s.c_str());
  ysync::jsonU32(u, "size", o.size);
  if (ysync::jsonString(u, "sha256", s) && s.size() == 64) {
    o.hasSha = true;
    for (size_t i = 0; i < 32; ++i) {
      int hi = hexVal(s[2 * i]), lo = hexVal(s[2 * i + 1]);
      if (hi < 0 || lo < 0) {
        o.hasSha = false;
        break;
      }
      o.sha256[i] = (uint8_t)(hi << 4 | lo);
    }
  }
  if (ysync::jsonString(u, "url", s) && s.size() < sizeof(o.url)) copy(o.url, sizeof(o.url), s.c_str());
  // Without a version, a sha256 or a url there is nothing to install.
  if (o.available && (!o.version[0] || !o.url[0] || !o.size || !o.hasSha)) o.available = false;
  return true;
}

bool offerPath(const char* url, const char* base, char* path, size_t cap) {
  if (!url || !cap) return false;
  const char* p = url;
  size_t bl = base ? strlen(base) : 0;
  if (strncmp(url, "https://", 8) == 0) {
    if (!bl || strncmp(url, base, bl) != 0 || url[bl] != '/') return false;  // another host: refused
    p = url + bl;
  }
  if (!pathChars(p) || strlen(p) >= cap) return false;
  copy(path, cap, p);
  return true;
}

const char* stateName(State s) {
  switch (s) {
    case State::Downloading: return "downloading";
    case State::Applied: return "applied";
    case State::Confirmed: return "confirmed";
    case State::RolledBack: return "rolled_back";
    case State::Rejected: return "rejected";
    case State::Failed: return "failed";
    default: return "idle";
  }
}

const char* waitText(Wait w) {
  switch (w) {
    case Wait::NoAnswer: return "the server does not report updates (no \"update\" in the heartbeat answer)";
    case Wait::NoUpdate: return "no newer firmware on the server";
    case Wait::NotNewer: return "server version is not newer";
    case Wait::Bad: return "this version was rolled back: waiting for a newer one";
    case Wait::TooManyFails: return "3 failed attempts: waiting for a newer version";
    case Wait::NotAllowed: return "waiting for Update now on the website";
    case Wait::RetryLater: return "last attempt failed: next try within an hour";
    case Wait::Paused: return "download stopped: a condition was lost, trying again later";
    case Wait::Unsafe: return "waiting for a safe moment";
    default: return "";
  }
}

uint32_t unsafeMask(const SafeInput& in, bool starting) {
  uint32_t m = 0;
  if (!in.staConnected) m |= U_STATION;
  else if (in.staUpMs < kStationStableMs) m |= U_STATION_STABLE;
  if (!in.staConnected || in.rssi == 0 || in.rssi < kMinRssi) m |= U_RSSI;
  if (in.timeTrust != 1 && in.timeTrust != 2) m |= U_TIME;
  if (in.pumpRunning) m |= U_PUMP;
  else if (in.pumpIdleMs < kPumpQuietMs) m |= U_PUMP_RECENT;
  if (in.wet) m |= U_WATER;
  if (in.uptimeMs < kMinUptimeMs) m |= U_UPTIME;
  if (starting && in.logWriting) m |= U_LOG;
  if (in.manualUpload) m |= U_MANUAL;
  return m;
}

std::string unsafeText(uint32_t m) {
  static const char* kNames[] = {"no Wi-Fi station", "station up less than 5 min", "weak signal",
                                 "time not confirmed", "pump running", "pump ran less than 2 min ago",
                                 "bilge water", "less than 10 min since start", "log being written",
                                 "page upload running"};
  std::string o;
  for (int i = 0; i < 10; ++i)
    if (m & (1u << i)) o += (o.empty() ? "" : ", ") + std::string(kNames[i]);
  return o;
}

// ---------- NetUpdate ----------

bool NetUpdate::begin(const NetDeps& d) {
  d_ = d;
  if (!d_.kv || !d_.fetch || !d_.fileHash || !d_.conditions || !d_.stream.flash || !d_.stream.hash) return false;
  uint8_t st = 0;
  d_.kv->getU8(kNs, kStKey, st);
  state_ = st <= (uint8_t)State::Failed && st != (uint8_t)State::Downloading ? (State)st : State::Idle;
  if (!d_.kv->getStr(kNs, kStVerKey, stateVer_, sizeof(stateVer_))) stateVer_[0] = 0;
  uint32_t r = 0;
  d_.kv->getU32(kNs, kStRsnKey, r);
  reason_ = (int32_t)r;
  if (!d_.kv->getStr(kNs, kBadKey, bad_, sizeof(bad_))) bad_[0] = 0;
  // Report of the stored state; written by firmware before 3.5.5 without these keys: open, nothing sent yet.
  repSent_ = repDone_ = 0;
  repFirstUtc_ = 0;
  d_.kv->getU8(kNs, kRepNKey, repSent_);
  d_.kv->getU32(kNs, kRepTKey, repFirstUtc_);
  d_.kv->getU8(kNs, kRepAckKey, repDone_);
  char repFor[48] = "";
  if (!d_.kv->getStr(kNs, kRepForKey, repFor, sizeof(repFor)) || reportKey() != repFor) {
    repSent_ = repDone_ = 0;  // the state was written without its report (older firmware): open again
    repFirstUtc_ = 0;
  }
  loadFails();
  char nv[17] = {};
  if (d_.kv->getStr(kNs, kNetVerKey, nv, sizeof(nv)) && nv[0]) {
    if (strcmp(nv, d_.running) == 0) {
      pendingServer_ = true;
    } else {  // installed from the server but we are the old firmware: the new one never confirmed itself
      markBad(nv);
      setState(State::RolledBack, nv, RB_DID_NOT_START);
      d_.kv->erase(kNs, kNetVerKey);
      clearTry();  // the attempt has its outcome: rolled back
    }
  }
  // A download was started and the run ended before its outcome (watchdog, power, crash): a failure (D96).
  if (!d_.kv->getStr(kNs, kTryVerKey, tryVer_, sizeof(tryVer_))) tryVer_[0] = 0;
  tries_ = 0;
  d_.kv->getU8(kNs, kTryNKey, tries_);
  if (tries_ && tryVer_[0] && strcmp(tryVer_, d_.running) != 0) {
    char v[sizeof(tryVer_)];
    copy(v, sizeof(v), tryVer_);
    clearTry();
    countFail(v);
    setState(State::Failed, v, FAIL_REBOOT);
  } else if (tries_ && !tryVer_[0]) {
    clearTry();  // counter without a version: nothing to count
  }
  return true;
}

void NetUpdate::clearTry() {
  tries_ = 0;
  tryVer_[0] = 0;
  d_.kv->erase(kNs, kTryVerKey);
  d_.kv->erase(kNs, kTryNKey);
}

void NetUpdate::countFail(const char* v) {
  if (strcmp(failVer_, v) != 0) {
    copy(failVer_, sizeof(failVer_), v);
    fails_ = 0;
  }
  if (fails_ < 255) ++fails_;
  d_.kv->setStr(kNs, kFailVerKey, failVer_);
  d_.kv->setU8(kNs, kFailNKey, fails_);
  if (fails_ >= kMaxFails) markBad(v);  // not installed automatically any more (D96)
}

void NetUpdate::loadFails() {
  if (!d_.kv->getStr(kNs, kFailVerKey, failVer_, sizeof(failVer_))) failVer_[0] = 0;
  fails_ = 0;
  d_.kv->getU8(kNs, kFailNKey, fails_);
}

void NetUpdate::setState(State st, const char* version, int32_t reason) {
  state_ = st;
  copy(stateVer_, sizeof(stateVer_), version);
  reason_ = reason;
  if (st == State::Downloading) return;  // RAM only: a restart during the download leaves the last result
  d_.kv->setU8(kNs, kStKey, (uint8_t)st);
  d_.kv->setStr(kNs, kStVerKey, stateVer_);
  d_.kv->setU32(kNs, kStRsnKey, (uint32_t)reason);
  // A new state is a new report: into every heartbeat again until acknowledged (D98).
  ++repSeq_;
  sentPending_ = false;
  repSent_ = 0;
  repFirstUtc_ = 0;
  repDone_ = 0;
  saveReport();
}

std::string NetUpdate::reportKey() const {
  return std::string(stateName(state_)) + "/" + stateVer_ + "/" + std::to_string(reason_);
}

void NetUpdate::saveReport() {
  d_.kv->setStr(kNs, kRepForKey, reportKey().c_str());
  d_.kv->setU8(kNs, kRepNKey, repSent_);
  d_.kv->setU32(kNs, kRepTKey, repFirstUtc_);
  d_.kv->setU8(kNs, kRepAckKey, repDone_);
}

std::string NetUpdate::heartbeatOta() {
  if (repDone_) return std::string();
  sentSeq_ = repSeq_;
  sentPending_ = true;
  return otaJson();
}

void NetUpdate::onHeartbeatAnswer(const std::string& answer) {
  if (!sentPending_) return;
  sentPending_ = false;
  if (sentSeq_ != repSeq_ || repDone_) return;  // the state changed after that heartbeat left
  uint32_t now = 0;
  ysync::jsonU32(answer, "server_time_utc", now);
  if (repSent_ < 255) ++repSent_;
  if (!repFirstUtc_) repFirstUtc_ = now;
  std::string ack;
  const char* v = state_ == State::Idle ? d_.running : stateVer_;
  if (ysync::jsonString(answer, "ota_ack", ack) && ack == v) repDone_ = 1;
  else if (repSent_ >= kReportMinSent && now && repFirstUtc_ && now - repFirstUtc_ >= kReportHoldS) repDone_ = 2;
  saveReport();
}

bool NetUpdate::isBad(const char* v) const {
  if (!v || !v[0]) return false;
  size_t n = strlen(v);
  for (const char* p = bad_; (p = strstr(p, v)) != nullptr; p += n)
    if ((p == bad_ || p[-1] == ',') && (p[n] == ',' || p[n] == 0)) return true;
  return false;
}

void NetUpdate::markBad(const char* v) {
  if (!v || !v[0] || isBad(v)) return;
  std::string list = bad_;
  size_t count = list.empty() ? 0 : 1;
  for (char c : list) count += c == ',';
  while (count >= kBadMax) {  // forget the oldest
    size_t comma = list.find(',');
    list = comma == std::string::npos ? "" : list.substr(comma + 1);
    --count;
  }
  list += (list.empty() ? "" : ",") + std::string(v);
  copy(bad_, sizeof(bad_), list.c_str());
  d_.kv->setStr(kNs, kBadKey, bad_);
}

void NetUpdate::confirmed() {
  pendingServer_ = false;
  d_.kv->erase(kNs, kNetVerKey);
  clearTry();
  if (strcmp(failVer_, d_.running) == 0) {
    failVer_[0] = 0;
    fails_ = 0;
    d_.kv->erase(kNs, kFailVerKey);
    d_.kv->erase(kNs, kFailNKey);
  }
  setState(State::Confirmed, d_.running, 0);
}

void NetUpdate::rollingBack(int32_t reason) {
  pendingServer_ = false;
  markBad(d_.running);
  setState(State::RolledBack, d_.running, reason);
  d_.kv->erase(kNs, kNetVerKey);
  clearTry();
}

Result NetUpdate::tick(uint64_t now) {
  unsafe_ = 0;
  if (!offer_.present) {
    wait_ = Wait::NoAnswer;
    return Result::None;
  }
  if (!offer_.available) {
    wait_ = Wait::NoUpdate;
    return Result::None;
  }
  if (compareVersions(offer_.version, d_.running) <= 0) {
    wait_ = Wait::NotNewer;
    return Result::None;
  }
  if (isBad(offer_.version)) {
    wait_ = Wait::Bad;
    return Result::None;
  }
  uint8_t f = strcmp(failVer_, offer_.version) == 0 ? fails_ : 0;
  if (f >= kMaxFails) {
    wait_ = Wait::TooManyFails;
    return Result::None;
  }
  if (!offer_.allowed) {
    wait_ = Wait::NotAllowed;
    return Result::None;
  }
  // Not more than once an hour; after a restart the hour counts from the start.
  if (f && (failedThisRun_ ? now - lastFailMs_ : now) < kRetryMs) {
    wait_ = Wait::RetryLater;
    return Result::Waiting;
  }
  if (paused_ && now - pausedMs_ < kPauseMs) {
    wait_ = Wait::Paused;
    return Result::Waiting;
  }
  paused_ = false;
  SafeInput in;
  d_.conditions(in, d_.condCtx);
  unsafe_ = unsafeMask(in, true);
  if (unsafe_) {
    wait_ = Wait::Unsafe;
    return Result::Waiting;
  }
  wait_ = Wait::None;
  return download(now);
}

bool NetUpdate::sink(const uint8_t* d, size_t n, void* ctx) {
  NetUpdate& u = *static_cast<NetUpdate*>(ctx);
  if (u.got_ + n > u.limit_) {  // longer than announced
    u.offerMismatch_ = true;
    return false;
  }
  u.got_ += (uint32_t)n;
  u.d_.fileHash->update(d, n);
  bool hadManifest = u.stream_.manifestDone();
  if (u.stream_.feed(d, n)) return false;
  if (!hadManifest && u.stream_.manifestDone() && strncmp(u.stream_.manifest().version, u.offer_.version, 16) != 0) {
    u.offerMismatch_ = true;  // signed for another version than announced
    return false;
  }
  uint64_t t = u.d_.clockMs ? u.d_.clockMs() : 0;
  if (t - u.checkMs_ >= kCheckEveryMs) {
    u.checkMs_ = t;
    SafeInput in;
    u.d_.conditions(in, u.d_.condCtx);
    if (uint32_t m = unsafeMask(in, false)) {
      u.lostMask_ = m;
      return false;
    }
  }
  return true;
}

Result NetUpdate::download(uint64_t now) {
  char path[sizeof(offer_.url)];
  if (!offerPath(offer_.url, d_.base, path, sizeof(path))) return failWith(State::Failed, FAIL_URL, now);
  State prevSt = state_;
  char prevVer[sizeof(stateVer_)];
  copy(prevVer, sizeof(prevVer), stateVer_);
  int32_t prevRsn = reason_;
  // Counted before the first byte: if the run ends during the download, the next start counts a failure (D96).
  if (strcmp(tryVer_, offer_.version) != 0) {
    copy(tryVer_, sizeof(tryVer_), offer_.version);
    tries_ = 0;
  }
  if (tries_ < 255) ++tries_;
  d_.kv->setStr(kNs, kTryVerKey, tryVer_);
  d_.kv->setU8(kNs, kTryNKey, tries_);
  if (d_.event) d_.event(ylog::EV_OTA_STARTED, 0);
  StreamConfig c = d_.stream;
  c.running = d_.running;
  stream_.start(c);
  d_.fileHash->start();
  got_ = 0;
  limit_ = offer_.size + (uint32_t)kManifestSize;  // the announced size may be the file or the image
  checkMs_ = d_.clockMs ? d_.clockMs() : 0;
  lostMask_ = 0;
  offerMismatch_ = false;
  downloading_ = true;
  state_ = State::Downloading;
  copy(stateVer_, sizeof(stateVer_), offer_.version);
  reason_ = 0;

  ysync::FetchResult r;
  for (uint8_t attempt = 0;; ++attempt) {
    uint32_t before = got_;
    r = d_.fetch(path, got_, sink, this, d_.fetchCtx);
    if (stream_.reject() || lostMask_ || offerMismatch_) break;
    bool okStatus = r.status == 200 || r.status == 206;
    if (okStatus && r.complete) break;
    bool broke = got_ > before && (r.status < 0 || okStatus);  // data came, then the connection ended early
    if (!broke || attempt >= kResumes) break;
    SafeInput in;
    d_.conditions(in, d_.condCtx);
    if (uint32_t m = unsafeMask(in, false)) {
      lostMask_ = m;
      break;
    }
  }
  downloading_ = false;
  uint64_t end = d_.clockMs ? d_.clockMs() : now;

  if (lostMask_) {  // not a failure: try again after a pause, when the conditions hold again
    clearTry();
    stream_.abort(REJ_INCOMPLETE);
    state_ = prevSt;
    copy(stateVer_, sizeof(stateVer_), prevVer);
    reason_ = prevRsn;
    paused_ = true;
    pausedMs_ = end;
    unsafe_ = lostMask_;
    wait_ = Wait::Paused;
    return Result::Paused;
  }
  if (offerMismatch_) return failWith(State::Rejected, REJ_OFFER, end);
  if (stream_.reject()) return failWith(State::Rejected, stream_.reject(), end);
  if (r.status != 200 && r.status != 206)
    return failWith(State::Failed, r.status >= 0 ? FAIL_HTTP : got_ ? FAIL_BROKEN : FAIL_CONNECT, end);
  if (!r.complete) return failWith(State::Failed, FAIL_BROKEN, end);

  // Whole file received: it must be what the server announced (file or image size / SHA-256, D89).
  const Manifest& m = stream_.manifest();
  bool sizeOk = got_ == offer_.size ||
                (stream_.manifestDone() && got_ == offer_.size + kManifestSize && m.size == offer_.size);
  uint8_t h[32];
  d_.fileHash->finish(h);
  bool shaOk = memcmp(h, offer_.sha256, 32) == 0 ||
               (stream_.manifestDone() && memcmp(m.sha256, offer_.sha256, 32) == 0);
  if (!sizeOk || !shaOk) return failWith(State::Rejected, REJ_OFFER, end);
  if (int32_t rej = stream_.finish()) return failWith(State::Rejected, rej, end);

  d_.kv->setStr(kNs, kNetVerKey, m.version);
  setState(State::Applied, m.version, 0);
  if (d_.event) d_.event(ylog::EV_OTA_APPLIED, 1);
  wait_ = Wait::None;
  return Result::Installed;
}

Result NetUpdate::failWith(State st, int32_t reason, uint64_t now) {
  if (stream_.active()) stream_.abort(st == State::Rejected ? reason : REJ_INCOMPLETE);
  downloading_ = false;
  if (tries_) clearTry();  // the outcome is known in this run
  countFail(offer_.version);
  failedThisRun_ = true;
  lastFailMs_ = now;
  setState(st, offer_.version, reason);
  if (st == State::Rejected && d_.event) d_.event(ylog::EV_OTA_REJECTED, reason);
  wait_ = fails_ >= kMaxFails ? Wait::Bad : Wait::RetryLater;
  return Result::Failed;
}

NetStatus NetUpdate::status(uint64_t now) const {
  NetStatus s;
  s.offer = offer_;
  s.wait = wait_;
  s.unsafe = unsafe_;
  s.state = state_;
  copy(s.stateVersion, sizeof(s.stateVersion), stateVer_);
  s.reason = reason_;
  s.fails = offer_.version[0] && strcmp(failVer_, offer_.version) == 0 ? fails_ : 0;
  if (wait_ == Wait::RetryLater) {
    uint64_t since = failedThisRun_ ? now - lastFailMs_ : now;
    s.retryInS = since < kRetryMs ? (uint32_t)((kRetryMs - since + 999) / 1000) : 0;
  } else if (wait_ == Wait::Paused) {
    uint64_t since = now - pausedMs_;
    s.retryInS = since < kPauseMs ? (uint32_t)((kPauseMs - since + 999) / 1000) : 0;
  }
  s.received = got_;
  s.total = downloading_ ? offer_.size : 0;
  copy(s.bad, sizeof(s.bad), bad_);
  s.reportOpen = repDone_ == 0;
  s.reportSent = repSent_;
  s.reportAcked = repDone_ == 1;
  return s;
}

std::string NetUpdate::otaJson() const {
  const char* v = state_ == State::Idle ? d_.running : stateVer_;
  std::string o = std::string("{\"state\":\"") + stateName(state_) + "\",\"version\":\"";
  for (const char* p = v; *p; ++p)
    if (*p != '"' && *p != '\\' && (unsigned char)*p >= 0x20 && (unsigned char)*p < 0x7F) o += *p;
  return o + "\",\"reason\":" + std::to_string(state_ == State::Idle ? 0 : reason_) + "}";
}

// ---------- Confirmer ----------

Verdict Confirmer::step(const ConfirmInput& in, int32_t& reason) {
  reason = 0;
  if (!selfOk_) {
    if (in.selfTestOk && in.uptimeMs < kSelfTestDeadlineMs) selfOk_ = true;
    else if (in.uptimeMs >= kSelfTestDeadlineMs) {
      reason = RB_SELF_TEST;
      return Verdict::Rollback;
    } else {
      return Verdict::Wait;
    }
  }
  if (!server_) return Verdict::Confirm;
  if (in.staConnected && in.syncOn) staSeen_ = true;
  if (in.heartbeatsOk) return Verdict::Confirm;
  if (in.uptimeMs < kHeartbeatWindowMs) return Verdict::Wait;
  if (staSeen_) {
    reason = RB_NO_HEARTBEAT;
    return Verdict::Rollback;
  }
  return Verdict::Confirm;  // no station (or sending off) for 10 min: the self-test decides
}

std::string pendingText(uint32_t mask) {
  static const struct { uint32_t bit; const char* text; } kNames[] = {
      {PB_NETWORK, "Wi-Fi (station or access point)"}, {PB_HEARTBEAT, "first heartbeat accepted by the server"},
      {PB_NVS, "settings storage (NVS)"},               {PB_NVS_SEC, "key storage (NVS secrets)"},
      {PB_LOG, "log writes"},                           {PB_TASKS, "all tasks running"},
      {PB_FORCED, "forced failure (test build)"}};
  std::string o;
  uint32_t known = 0;
  for (const auto& n : kNames) {
    known |= n.bit;
    if (mask & n.bit) o += (o.empty() ? "" : ", ") + std::string(n.text);
  }
  if (mask & ~known) {
    char b[32];
    snprintf(b, sizeof(b), "other (0x%lx)", (unsigned long)(mask & ~known));
    o += (o.empty() ? "" : ", ") + std::string(b);
  }
  return o;
}

std::string rollbackNote(int32_t reason, RunEnd end, bool checked, uint32_t pendingMask, const char* restartWhy) {
  if (reason == RB_SELF_TEST) {
    std::string p = pendingText(pendingMask & ~(uint32_t)PB_HEARTBEAT);
    return "self-test failed: " + (p.empty() ? std::string("not passed within 120 s") : p);
  }
  if (reason == RB_NO_HEARTBEAT) return "no heartbeat accepted by the server within 10 min";
  if (reason != RB_DID_NOT_START) return "";
  std::string o;
  switch (end) {
    case RunEnd::PowerLost: o = "power was lost before confirmation"; break;
    case RunEnd::Brownout: o = "supply voltage dropped (brownout) before confirmation"; break;
    case RunEnd::Crash: o = "new firmware crashed before confirmation"; break;
    case RunEnd::Watchdog: o = "watchdog restart before confirmation"; break;
    case RunEnd::Restart:
      o = "restarted before confirmation";
      if (restartWhy && restartWhy[0]) o += std::string(" (") + restartWhy + ")";
      break;
    case RunEnd::ResetButton: o = "reset button pressed before confirmation"; break;
    case RunEnd::Usb: o = "reset over USB before confirmation"; break;
    default: o = "new firmware did not start"; break;
  }
  if (!checked) o += "; stopped before its first self-test (10 s)";
  else if (pendingMask) o += "; still waiting for: " + pendingText(pendingMask);
  return o;
}

}  // namespace yota
