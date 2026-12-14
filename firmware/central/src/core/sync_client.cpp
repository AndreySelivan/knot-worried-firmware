#include "sync_client.h"

#include <memory>

#include <stdio.h>
#include <string.h>

#include "log_format.h"
#include "log_types.h"

namespace ysync {
namespace {

const char* kNs = "ym-cloud";
const char* kClaimKey = "claim";  // Claim
const char* kEmailKey = "email";  // masked
const char* kSentAtKey = "sent_at";  // utc of the last link e-mail
const char* kBlockedKey = "blocked";  // 1 = the server answered 403 "Not available" (D102)
// Written by 3.2.0 before the server contract (random device_id, registration flag): removed at start.
const char* kOldIdKey = "dev_uid";
const char* kOldRegKey = "reg";

bool isHex(const char* s, size_t len) {
  if (strlen(s) != len) return false;
  for (size_t i = 0; i < len; ++i) {
    char c = s[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

void randomHex(void (*rnd)(uint8_t*, size_t), char* out, size_t hexLen) {
  uint8_t b[32];
  size_t n = hexLen / 2;
  rnd(b, n);
  static const char* kHex = "0123456789abcdef";
  for (size_t i = 0; i < n; ++i) {
    out[2 * i] = kHex[b[i] >> 4];
    out[2 * i + 1] = kHex[b[i] & 15];
  }
  out[hexLen] = 0;
  ycred::CredStore::wipe(b, sizeof(b));
}

void copy(char* out, size_t cap, const char* s) {
  snprintf(out, cap, "%s", s ? s : "");
}

// JSON string literal (inputs are already validated; this only keeps the JSON well-formed).
std::string q(const char* s) {
  std::string o = "\"";
  for (; *s; ++s) {
    unsigned char c = (unsigned char)*s;
    if (c == '"' || c == '\\') {
      o += '\\';
      o += (char)c;
    } else if (c >= 0x20 && c < 0x7F) {
      o += (char)c;
    }
  }
  return o + "\"";
}

std::string num(uint32_t v) {
  char b[12];
  snprintf(b, sizeof(b), "%lu", (unsigned long)v);
  return b;
}

bool isAuthFailure(int status) { return status == 401 || status == 403; }

// 403 with {"detail":"<text>"} (D102).
bool is403(const HttpResult& r, const char* detail) {
  std::string d;
  return r.status == 403 && jsonString(r.body, "detail", d) && d == detail;
}

}  // namespace

// ---------- helpers ----------

bool validEmail(const char* e) {
  if (!e) return false;
  size_t n = strlen(e);
  if (n < 5 || n > 254) return false;
  const char* at = strchr(e, '@');
  if (!at || strchr(at + 1, '@')) return false;
  size_t local = (size_t)(at - e);
  const char* dom = at + 1;
  size_t dn = strlen(dom);
  if (local == 0 || local > 64 || dn < 3) return false;
  if (!strchr(dom, '.') || dom[0] == '.' || dom[0] == '-' || dom[dn - 1] == '.' || dom[dn - 1] == '-') return false;
  if (strstr(dom, "..")) return false;
  for (size_t i = 0; i < n; ++i) {
    unsigned char c = (unsigned char)e[i];
    if (c <= 0x20 || c >= 0x7F || strchr("\"\\<>,;:()[]", c)) return false;
  }
  for (size_t i = 0; i < dn; ++i) {
    char c = dom[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.'))
      return false;
  }
  return true;
}

void maskEmail(const char* e, char* out, size_t cap) {
  if (!cap) return;
  const char* at = e ? strchr(e, '@') : nullptr;
  if (!at || at == e) {
    copy(out, cap, "");
    return;
  }
  snprintf(out, cap, "%c***%s", e[0], at);
}

std::string base64(const uint8_t* p, size_t n) {
  static const char* kAlpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string o;
  o.reserve((n + 2) / 3 * 4);
  size_t i = 0;
  for (; i + 2 < n; i += 3) {
    uint32_t v = (uint32_t)p[i] << 16 | (uint32_t)p[i + 1] << 8 | p[i + 2];
    o += kAlpha[v >> 18];
    o += kAlpha[(v >> 12) & 63];
    o += kAlpha[(v >> 6) & 63];
    o += kAlpha[v & 63];
  }
  if (i < n) {
    uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0);
    o += kAlpha[v >> 18];
    o += kAlpha[(v >> 12) & 63];
    o += i + 1 < n ? kAlpha[(v >> 6) & 63] : '=';
    o += '=';
  }
  return o;
}

// Position just after `"key"\s*:\s*`, or npos.
static size_t valueAt(const std::string& j, const char* key) {
  std::string pat = std::string("\"") + key + "\"";
  size_t pos = 0;
  while ((pos = j.find(pat, pos)) != std::string::npos) {
    size_t p = pos + pat.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) ++p;
    if (p < j.size() && j[p] == ':') {
      ++p;
      while (p < j.size() && (j[p] == ' ' || j[p] == '\t' || j[p] == '\r' || j[p] == '\n')) ++p;
      return p;
    }
    pos += pat.size();
  }
  return std::string::npos;
}

bool jsonString(const std::string& j, const char* key, std::string& out) {
  out.clear();
  size_t p = valueAt(j, key);
  if (p == std::string::npos || p >= j.size() || j[p] != '"') return false;
  for (++p; p < j.size(); ++p) {
    char c = j[p];
    if (c == '"') return true;
    if (c != '\\') {
      out += c;
      continue;
    }
    if (++p >= j.size()) return false;
    switch (j[p]) {
      case 'n': out += '\n'; break;
      case 't': out += '\t'; break;
      case 'r': out += '\r'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'u': {
        if (p + 4 >= j.size()) return false;
        unsigned v = 0;
        for (int k = 1; k <= 4; ++k) {
          char h = j[p + k];
          v = v * 16 + (unsigned)(h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10
                                  : h >= 'A' && h <= 'F' ? h - 'A' + 10 : 0);
        }
        out += v < 0x80 ? (char)v : '?';
        p += 4;
        break;
      }
      default: out += j[p];
    }
  }
  return false;  // unterminated
}

bool jsonBool(const std::string& j, const char* key, bool& out) {
  size_t p = valueAt(j, key);
  if (p == std::string::npos) return false;
  if (j.compare(p, 4, "true") == 0) out = true;
  else if (j.compare(p, 5, "false") == 0) out = false;
  else return false;
  return true;
}

bool jsonU32(const std::string& j, const char* key, uint32_t& out) {
  size_t p = valueAt(j, key);
  if (p == std::string::npos || p >= j.size() || j[p] < '0' || j[p] > '9') return false;
  uint64_t v = 0;
  for (; p < j.size() && j[p] >= '0' && j[p] <= '9'; ++p) {
    v = v * 10 + (uint64_t)(j[p] - '0');
    if (v > 0xFFFFFFFFull) return false;
  }
  out = (uint32_t)v;
  return true;
}

// ---------- client ----------

bool SyncClient::eraseBinding(ykv::KvStore& kv) {
  return kv.erase(kNs, kClaimKey) == ykv::Result::Ok && kv.erase(kNs, kEmailKey) == ykv::Result::Ok &&
         kv.erase(kNs, kSentAtKey) == ykv::Result::Ok;
}

bool SyncClient::begin(const Deps& d) {
  d_ = d;
  if (!d_.kv || !d_.creds || !d_.http || !d_.log || !d_.random || !d_.deviceId) return false;
  copy(id_, sizeof(id_), d_.deviceId);
  for (char* c = id_ + (strncmp(id_, "YM-", 3) == 0 ? 3 : 0); *c; ++c)  // server pattern ^YM-[0-9a-f]{12}$
    if (*c >= 'A' && *c <= 'F') *c = (char)(*c - 'A' + 'a');
  d_.kv->erase(kNs, kOldIdKey);
  d_.kv->erase(kNs, kOldRegKey);
  uint8_t claim = 0;
  d_.kv->getU8(kNs, kClaimKey, claim);
  if (!d_.kv->getStr(kNs, kEmailKey, email_, sizeof(email_))) email_[0] = 0;
  claim_ = claim <= (uint8_t)Claim::Linked ? (Claim)claim : Claim::None;
  d_.kv->getU32(kNs, kSentAtKey, claimSentAt_);
  uint8_t blocked = 0;
  d_.kv->getU8(kNs, kBlockedKey, blocked);
  blocked_ = blocked == 1;  // still blocked after a restart: the first request checks again, no new event
  registered_ = false;  // register once per run: the server answers "known" for the same key
  ycred::CredStore::wipe(lastEmail_, sizeof(lastEmail_));  // RAM-only state starts empty in each run
  clickSet_ = false;
  fastArmed_ = false;
  return ensureKey();
}

bool SyncClient::ensureKey() {
  ykv::Result r = d_.creds->read(ycred::CRED_SERVER_TOKEN, key_, sizeof(key_));
  if (r == ykv::Result::Ok && isHex(key_, kKeyHexLen)) {
    keyState_ = KeyState::Ok;
    return true;
  }
  // Only when there is no key at all and the secrets can be written: first start (contract v1, D72). A key that is
  // there but cannot be read (store error, secrets of a newer firmware) or is not 64 hex digits is never replaced
  // (D114): the server binding would be lost; sync stays off in this run.
  if (r != ykv::Result::NotFound || !d_.creds->writable()) {
    keyState_ = r == ykv::Result::Ok ? KeyState::Malformed : KeyState::Unreadable;
    ycred::CredStore::wipe(key_, sizeof(key_));
    return false;
  }
  randomHex(d_.random, key_, kKeyHexLen);
  if (!d_.creds->set(ycred::CRED_SERVER_TOKEN, key_)) {
    keyState_ = KeyState::NotSaved;
    ycred::CredStore::wipe(key_, sizeof(key_));
    return false;
  }
  keyState_ = KeyState::Created;
  return true;
}

void SyncClient::saveClaim() {
  d_.kv->setU8(kNs, kClaimKey, (uint8_t)claim_);
  d_.kv->setStr(kNs, kEmailKey, email_);
  d_.kv->setU32(kNs, kSentAtKey, claimSentAt_);
}

// heartbeat: linked, email_masked, claim_pending, claim_email_masked (newer servers; absent = no change).
void SyncClient::applyHeartbeat(const std::string& body) {
  bool linked = false, pending = false;
  if (!jsonBool(body, "linked", linked)) return;
  jsonBool(body, "claim_pending", pending);
  std::string e;
  Claim c = linked ? Claim::Linked : pending ? Claim::Pending : Claim::None;
  char mail[sizeof(email_)] = {};
  if (c == Claim::Linked && jsonString(body, "email_masked", e)) copy(mail, sizeof(mail), e.c_str());
  if (c == Claim::Pending && jsonString(body, "claim_email_masked", e)) copy(mail, sizeof(mail), e.c_str());
  if (c != Claim::None && !mail[0]) copy(mail, sizeof(mail), email_);
  uint32_t sentAtBefore = claimSentAt_;
  if (c == Claim::None) {  // not linked (yacht removed on the website, or no link waiting): start over
    claimSentAt_ = 0;
    ycred::CredStore::wipe(lastEmail_, sizeof(lastEmail_));
  }
  if (c == Claim::Linked) {  // back to the normal heartbeat at once
    clickSet_ = false;
    fastArmed_ = false;
  }
  if (c != claim_ || strcmp(mail, email_) != 0 || claimSentAt_ != sentAtBefore) {
    claim_ = c;
    copy(email_, sizeof(email_), mail);
    saveClaim();
  }
}

uint32_t SyncClient::heartbeatInterval(uint64_t nowMs) {
  if (claim_ == Claim::Linked) return kHeartbeatMs;
  bool click = clickSet_ && nowMs - clickAtMs_ < kFastAfterClaimMs;
  if (claim_ != Claim::Pending && !click) {
    fastArmed_ = false;
    return kHeartbeatMs;
  }
  if (!fastArmed_) {  // pending after a restart, or set by the server: a fresh 15-minute stretch
    fastArmed_ = true;
    fastFromMs_ = nowMs;
  }
  return nowMs - fastFromMs_ < kFastMaxMs ? kHeartbeatFastMs : kHeartbeatMs;
}

void SyncClient::ok(uint64_t, int status, bool unblocks) {
  if (unblocks) unblock(status);
  lastStatus_ = status;
  backoffMs_ = 0;
  retryAtMs_ = 0;
  if (!connected_) {
    connected_ = true;
    if (d_.event) d_.event(ylog::EV_SERVER_CONNECTED, status);
  }
}

void SyncClient::fail(uint64_t nowMs, int status, bool unblocks) {
  if (unblocks && (status > 0 || status == -2)) unblock(status);  // the server answered something else (-2: 200, bad body)
  lastStatus_ = status;
  backoffMs_ = backoffMs_ ? (backoffMs_ * 2 > kBackoffMaxMs ? kBackoffMaxMs : backoffMs_ * 2) : kBackoffFirstMs;
  retryAtMs_ = nowMs + backoffMs_;
  if (connected_) {
    connected_ = false;
    if (d_.event) d_.event(ylog::EV_SERVER_LOST, status);
  }
}

void SyncClient::authFailed(int status) {
  if (isAuthFailure(status)) registered_ = false;  // the server does not know this key: register again
}

bool SyncClient::blockedAnswer(uint64_t nowMs, const HttpResult& r) {
  if (!is403(r, "Not available")) return false;
  // The server answers: not a lost connection, the key is known (no new registration), no back-off doubling.
  lastStatus_ = r.status;
  backoffMs_ = 0;
  retryAtMs_ = nowMs + kBlockedRetryMs;
  if (!connected_) {
    connected_ = true;
    if (d_.event) d_.event(ylog::EV_SERVER_CONNECTED, r.status);
  }
  if (!blocked_) {
    blocked_ = true;
    d_.kv->setU8(kNs, kBlockedKey, 1);
    if (d_.event) d_.event(ylog::EV_SERVER_BLOCKED, r.status);
  }
  return true;
}

void SyncClient::unblock(int status) {
  if (!blocked_) return;
  blocked_ = false;
  d_.kv->erase(kNs, kBlockedKey);
  if (d_.event) d_.event(ylog::EV_SERVER_UNBLOCKED, status);
}

bool SyncClient::goodLink(uint64_t nowMs, const LinkInput& in) {
  bool strong = in.staConnected && in.rssi != 0 && in.rssi >= kGoodRssi;
  if (!strong) {
    goodTiming_ = false;
  } else if (!goodTiming_) {
    goodTiming_ = true;
    goodSinceMs_ = nowMs;
  }
  return goodTiming_ && nowMs - goodSinceMs_ >= kGoodForMs && in.internet;
}

Op SyncClient::tick(uint64_t nowMs, const LinkInput& in) {
  bool good = goodLink(nowMs, in);
  // Every request needs the station, a resolvable server and confirmed time (TLS checks dates too).
  if (!in.staConnected || !in.internet || (in.timeTrust != 1 && in.timeTrust != 2)) return Op::None;
  // The owner waits: a claim goes out at once; a repeat (after 429 / 502 / 503 / no answer) waits for its own
  // schedule only.
  if (claimEmail_[0] && (!claimRetry_ || nowMs >= claimRetryAtMs_))
    return registered_ ? doClaim(nowMs, in) : doRegister(nowMs, in);
  // Link state right after the button / "Check now"; while blocked only the Link button skips the 6-hour wait.
  if (hbNow_ && registered_ && !blocked_) return doHeartbeat(nowMs, in);
  if (nowMs < retryAtMs_) return Op::None;
  if (!registered_) return doRegister(nowMs, in);
  if (!good) return Op::None;
  if (d_.log->unsent() > 0) return doBatch(nowMs, in);
  if (!heartbeatDone_ || nowMs >= heartbeatAtMs_) return doHeartbeat(nowMs, in);
  return Op::None;
}

Op SyncClient::doRegister(uint64_t nowMs, const LinkInput&) {
  std::string body = "{\"device_id\":" + q(id_) + ",\"key\":" + q(key_) + ",\"fw\":" + q(d_.fw) + "}";
  HttpResult r = d_.http->post("/api/v1/device/register", id_, "", body);
  for (char& c : body) c = 0;  // carried the key
  std::string st;
  if (r.status == 200 && jsonString(r.body, "status", st) && (st == "registered" || st == "known")) {
    registered_ = true;
    conflict_ = false;
    ok(nowMs, r.status, false);
  } else if (blockedAnswer(nowMs, r)) {
    conflict_ = false;
    if (claimEmail_[0]) {
      endClaim();
      claimResult_ = ClaimResult::Blocked;
    }
  } else {
    conflict_ = r.status == 409;  // linked to an account with another key: the owner removes the yacht first
    fail(nowMs, r.status == 200 ? -2 : r.status, false);
    if (claimEmail_[0]) {  // the owner's claim cannot go out now
      endClaim();
      claimResult_ = conflict_ ? ClaimResult::Conflict : ClaimResult::Failed;
    }
  }
  return Op::Register;
}

Op SyncClient::doClaim(uint64_t nowMs, const LinkInput& in) {
  std::string body = "{\"email\":" + q(claimEmail_) + (resend_ ? ",\"resend\":true}" : "}");
  HttpResult r = d_.http->post("/api/v1/device/claim", id_, key_, body);
  std::string st, e;
  uint32_t v = 0;
  if (r.status == 200 && jsonString(r.body, "status", st) && st == "email_sent") {
    ok(nowMs, r.status);
    claimResult_ = ClaimResult::Sent;
    if (claim_ != Claim::Linked) claim_ = Claim::Pending;
    if (jsonString(r.body, "email_masked", e) && !e.empty()) copy(email_, sizeof(email_), e.c_str());
    else maskEmail(claimEmail_, email_, sizeof(email_));
    claimSentAt_ = jsonU32(r.body, "sent_at", v) && v ? v : in.utc;  // already_sent: the time of the first one
    copy(lastEmail_, sizeof(lastEmail_), claimEmail_);
    saveClaim();
    hbNow_ = true;
    clickSet_ = true;  // fast heartbeat: 5 min at least, a new 15-minute stretch
    clickAtMs_ = nowMs;
    fastArmed_ = true;
    fastFromMs_ = nowMs;
  } else if (r.status == 409) {
    ok(nowMs, r.status);  // the server answered
    claimResult_ = ClaimResult::Conflict;
  } else if (r.status == 429 || r.status == 502 || r.status == 503) {
    // By the status code only, the body is not read: 429 too many e-mails, 502 the e-mail did not go out,
    // 503 e-mail is not set up on the server. The server answered; the claim is repeated on its own schedule
    // (1, 2, 4 … 30 min) with the same address; the register / log / heartbeat pause is not touched.
    ok(nowMs, r.status);
    claimResult_ = r.status == 429 ? ClaimResult::TooMany
                   : r.status == 502 ? ClaimResult::MailNotSent
                                     : ClaimResult::MailNotSetUp;
    repeatClaim(nowMs);
    return Op::Claim;  // the address and "resend" stay for the repeat
  } else if (r.status < 0) {
    // No answer at all (network error, timeout): the connection is lost as for any request (event, shared pause),
    // and the claim is repeated on its own schedule like after 429 / 502 / 503.
    fail(nowMs, r.status);
    claimResult_ = ClaimResult::NoServer;
    repeatClaim(nowMs);
    return Op::Claim;
  } else if (r.status == 400 || r.status == 422) {
    ok(nowMs, r.status);
    claimResult_ = ClaimResult::Invalid;
  } else if (is403(r, "Limit reached")) {  // the owner's account limit (D102): the key is fine
    ok(nowMs, r.status);
    claimResult_ = ClaimResult::Limit;
  } else if (blockedAnswer(nowMs, r)) {
    claimResult_ = ClaimResult::Blocked;
  } else {
    authFailed(r.status);
    fail(nowMs, r.status == 200 ? -2 : r.status);
    claimResult_ = ClaimResult::Failed;
  }
  endClaim();
  return Op::Claim;
}

void SyncClient::repeatClaim(uint64_t nowMs) {
  claimBackoffMs_ = claimBackoffMs_ ? (claimBackoffMs_ * 2 > kBackoffMaxMs ? kBackoffMaxMs : claimBackoffMs_ * 2)
                                    : kBackoffFirstMs;
  claimRetryAtMs_ = nowMs + claimBackoffMs_;
  claimRetry_ = true;
}

void SyncClient::endClaim() {
  ycred::CredStore::wipe(claimEmail_, sizeof(claimEmail_));
  resend_ = false;
  claimRetry_ = false;
  claimRetryAtMs_ = 0;
  claimBackoffMs_ = 0;
}

Op SyncClient::doBatch(uint64_t nowMs, const LinkInput& in) {
  static uint8_t buf[kBatchMax * ylog::kRecordSize];
  uint32_t sent = d_.log->sentSeq(), first = 0, last = 0;
  size_t n = d_.log->read(sent, kBatchMax, buf, first, last);
  if (n == 0) return doHeartbeat(nowMs, in);  // counted as unsent but nothing readable
  std::string body = "{\"epoch\":" + num(d_.log->epoch()) + ",\"records\":\"" + base64(buf, n * ylog::kRecordSize) + "\"}";
  HttpResult r = d_.http->post("/api/v1/device/log", id_, key_, body);
  uint32_t ack = 0;
  if (r.status == 200 && jsonU32(r.body, "ack_seq", ack) && ack > sent) {
    if (ack > last) ack = last;  // never beyond what was sent
    d_.log->markSent(ack);
    lastSendUtc_ = in.utc;
    ok(nowMs, r.status);
  } else if (!blockedAnswer(nowMs, r)) {
    authFailed(r.status);
    fail(nowMs, r.status == 200 ? -2 : r.status);  // 200 without progress: bad answer
  }
  return Op::Batch;
}

std::string milliText(int32_t milli, int decimals) {
  if (decimals < 0) decimals = 0;
  if (decimals > 3) decimals = 3;
  int64_t scale = 1;
  for (int i = decimals; i < 3; ++i) scale *= 10;
  int64_t v = milli;
  bool neg = v < 0;
  if (neg) v = -v;
  v = (v + scale / 2) / scale;  // rounded to the decimals kept
  int64_t div = 1;
  for (int i = 0; i < decimals; ++i) div *= 10;
  std::string out = (neg && v) ? "-" : "";
  out += std::to_string(v / div);
  if (decimals) {
    std::string frac = std::to_string(v % div);
    out += "." + std::string((size_t)decimals - frac.size(), '0') + frac;
  }
  return out;
}

std::string sensorsJson(const SensorSnapshot& s) {
  auto n = [](bool has, int32_t milli, int dec) { return has ? milliText(milli, dec) : std::string("null"); };
  return std::string("{\"water\":") + (s.hasWater ? (s.wet ? "\"water\"" : "\"dry\"") : "null") +
         ",\"pump\":" + (s.hasPump ? (s.pumpOn ? "\"on\"" : "\"off\"") : "null") +
         ",\"current_a\":" + n(s.hasCurrent, s.currentMa, 2) + ",\"voltage_v\":" + n(s.hasVoltage, s.voltageMv, 2) +
         ",\"temp_c\":" + n(s.hasTemp, s.tempMc, 1) + ",\"humidity_pct\":" + n(s.hasHumidity, s.humidityMilli, 1) +
         "}";
}

void pickTemp(uint8_t ds18b20Found, bool t1Valid, int32_t t1Mc, bool shtValid, int32_t shtMc, SensorSnapshot& o) {
  bool sht = !ds18b20Found && shtValid;
  o.hasTemp = ds18b20Found ? t1Valid : sht;
  o.tempMc = ds18b20Found ? t1Mc : shtMc;
  if (!o.hasTemp) o.tempMc = 0;
}

std::string limitsJson(const LimitsSnapshot& l) {
  std::string out = "{";
  if (l.hasVolt) out += "\"v_low\":" + milliText(l.vLowMv, 2) + ",\"v_high\":" + milliText(l.vHighMv, 2);
  if (l.temps) {
    if (l.hasVolt) out += ",";
    out += "\"temps\":[";
    std::string low = milliText(l.tLowC10 * 100, 1), high = milliText(l.tHighC10 * 100, 1);
    for (uint8_t i = 0; i < l.temps && i < kLimitsMaxTemps; ++i) {
      std::string ch = std::to_string((unsigned)l.tempCh[i]);
      if (i) out += ",";
      out += "{\"ch\":" + ch + ",\"name\":\"T" + ch + "\",\"low\":" + low + ",\"high\":" + high + "}";
    }
    out += "]";
  }
  return out + "}";
}

namespace {
// Number with trailing zeros of the fraction removed: 10.80 -> 10.8, 15.00 -> 15.
std::string trimmed(int32_t milli, int decimals) {
  std::string t = milliText(milli, decimals);
  if (t.find('.') == std::string::npos) return t;
  while (t.back() == '0') t.pop_back();
  if (t.back() == '.') t.pop_back();
  return t;
}
}  // namespace

std::string jsonUtf8(const char* s) {
  std::string o = "\"";
  const unsigned char* p = (const unsigned char*)s;
  while (*p) {
    unsigned char c = *p;
    if (c < 0x80) {
      if (c == '"' || c == '\\') {
        o += '\\';
        o += (char)c;
      } else if (c >= 0x20 && c < 0x7F) {
        o += (char)c;
      }
      ++p;
      continue;
    }
    int len = c >= 0xF0 && c <= 0xF4 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 && c <= 0xDF ? 2 : 0;
    if (c >= 0xF5) len = 0;
    int k = 1;
    while (len && k < len && (p[k] & 0xC0) == 0x80) ++k;
    if (!len || k < len) {  // broken sequence: skip one byte
      ++p;
      continue;
    }
    o.append((const char*)p, (size_t)len);
    p += len;
  }
  return o + "\"";
}

// v2 (D111 section 4): id, t, src, sh, p, lo, hi, on, off, n, d, x, always in this order (the revision depends on
// it). v1 for a D108 server (D111 section 9.2): the D108 order; "pump" = Priority of a current channel; lo / hi only
// with Priority and never for current channels; the name cut to 20 bytes; no p, d, x.
std::string chdArray(const ChannelsSnapshot& s, int version) {
  std::string o = "[";
  for (uint8_t i = 0; i < s.n && i < kChannelsMax; ++i) {
    const ChannelEntry& e = s.e[i];
    int dec = e.type == 'v' ? 2 : e.type == 'i' ? 3 : 1;
    bool cur = e.type == 'i', norm = e.prio && e.type != 'w';
    if (i) o += ",";
    o += "{\"id\":" + jsonUtf8(e.id) + ",\"t\":\"" + std::string(1, e.type) + "\",\"src\":" + num(e.src);
    std::string sh = e.shuntUohm ? ",\"sh\":" + trimmed((int32_t)e.shuntUohm, 3) : std::string();
    std::string pumpOn = ",\"on\":" + trimmed(e.onMa, 3) + ",\"off\":" + trimmed(e.offMa, 3);
    if (version >= 2) {
      o += sh;
      if (e.prio) o += ",\"p\":1";
      if (norm && e.hasLo) o += ",\"lo\":" + trimmed(e.lo, dec);
      if (norm && e.hasHi) o += ",\"hi\":" + trimmed(e.hi, dec);
      if (cur && e.prio) o += pumpOn;
      if (e.name[0]) o += ",\"n\":" + jsonUtf8(e.name);
      if (!e.show) o += ",\"d\":0";
      const ysens::ChannelWords& w = e.words;
      if (w.n >= 2 && w.n <= ysens::kWordsMax) {
        o += ",\"x\":[";
        for (uint8_t k = 0; k < w.n; ++k) {
          if (k) o += ",";
          if (k && e.type != 'w') o += trimmed(w.b[k - 1], dec) + ",";
          o += jsonUtf8(w.t[k]);
        }
        o += "]";
      }
    } else {
      if (norm && !cur && e.hasLo) o += ",\"lo\":" + trimmed(e.lo, dec);
      if (norm && !cur && e.hasHi) o += ",\"hi\":" + trimmed(e.hi, dec);
      o += sh;
      if (cur && e.prio) o += ",\"pump\":1" + pumpOn;
      if (e.name[0]) {
        char n[kChanNameLenV1 + 1];
        ysens::utf8Cut(n, e.name, kChanNameLenV1);
        o += ",\"n\":" + jsonUtf8(n);
      }
    }
    o += "}";
  }
  return o + "]";
}

std::string chanRev(const std::string& t) {
  uint16_t crc = 0xFFFF;
  for (unsigned char c : t) {
    crc ^= (uint16_t)(c << 8);
    for (int b = 0; b < 8; ++b) crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
  }
  char h[5];
  snprintf(h, sizeof(h), "%04x", (unsigned)crc);
  return h;
}

std::string chvJson(const ChannelsSnapshot& s, const std::string& rev, int version) {
  std::string o = "{\"r\":\"" + rev + "\",\"v\":[";
  uint32_t mask = 0;
  for (uint8_t i = 0; i < s.n && i < kChannelsMax; ++i) {
    const ChannelEntry& e = s.e[i];
    if (i) o += ",";
    if (!e.valid) o += "null";
    else if (e.type == 'w') o += e.value ? "\"wet\"" : "\"dry\"";
    else o += milliText(e.value, e.decimals);
    if (e.out && e.prio) mask |= 1UL << i;  // channels without Priority: always 0 (D111 section 6.1)
  }
  o += "]";
  if (version >= 2) o += ",\"o\":" + num(mask);
  return o + "}";
}

std::string SyncClient::channelsArray() {
  if (!d_.channels) return "";
  std::unique_ptr<ChannelsSnapshot> cs(new ChannelsSnapshot());  // ~6 KB: off the task stack
  d_.channels(*cs);
  return chdArray(*cs, channelsVersion() == 2 ? 2 : 1);
}

void SyncClient::limitsChanged() {
  if (chServer_ && d_.channels && (!chdSent_ || channelsArray() != chdLast_)) hbNow_ = true;
  if (!d_.limits || channelsVersion() == 2) return;  // no "limits" for a v2 server (D111)
  LimitsSnapshot l;
  d_.limits(l);
  if (!limitsSent_ || limitsJson(l) != limitsLast_) hbNow_ = true;
}

Op SyncClient::doHeartbeat(uint64_t nowMs, const LinkInput& in) {
  std::string body = "{\"fw\":" + q(d_.fw) + ",\"uptime_s\":" + num(in.uptimeS) + ",\"rssi\":" +
                     std::to_string((int)in.rssi) + ",\"log_used_pct\":" + num(d_.log->usedPct()) +
                     ",\"time_trust\":" + num(in.timeTrust) + ",\"device_utc\":" + num(in.utc) +
                     ",\"time_source\":" + num(in.utc ? in.timeTrust : 0);
  bool v2 = channelsVersion() == 2;
  if (!v2) {  // a v2 server takes the simple summary from chd / chv (D111 section 6.3)
    SensorSnapshot snap;
    if (d_.sensors) d_.sensors(snap);
    body += ",\"sensors\":" + sensorsJson(snap);
  }
  std::string limits;  // "" = not in this heartbeat
  if (d_.limits && !v2) {
    LimitsSnapshot l;
    d_.limits(l);
    std::string j = limitsJson(l);
    if (!limitsSent_ || j != limitsLast_ || nowMs - limitsAtMs_ >= kLimitsRefreshMs) limits = j;
  }
  if (!limits.empty()) body += ",\"limits\":" + limits;
  // Channels (D108): only for a server that answered "ch_rev". The description goes with the first accepted
  // heartbeat of the run, when it differs from what the server stored, and every 6 hours; values always.
  std::string chArr, chRev;
  bool withChd = false;
  if (chServer_ && d_.channels) {
    std::unique_ptr<ChannelsSnapshot> cs(new ChannelsSnapshot());
    d_.channels(*cs);
    int v = v2 ? 2 : 1;
    chArr = chdArray(*cs, v);
    chRev = chanRev(chArr);
    withChd = !chdSent_ || chRev != chRev_ || chArr != chdLast_ || nowMs - chdAtMs_ >= kLimitsRefreshMs;
    if (v2) body += ",\"lh\":" + num(cs->lh);
    if (withChd) body += ",\"chd\":{\"v\":" + num((uint32_t)v) + ",\"r\":\"" + chRev + "\",\"c\":" + chArr + "}";
    body += ",\"chv\":" + chvJson(*cs, chRev, v);
  }
  if (d_.otaJson) {
    std::string o = d_.otaJson();
    if (!o.empty()) body += ",\"ota\":" + o;
  }
  body += "}";
  lastHbBody_ = body;
  HttpResult r = d_.http->post("/api/v1/device/heartbeat", id_, key_, body);
  uint32_t t = 0;
  hbNow_ = false;
  if (r.status == 200 && jsonU32(r.body, "server_time_utc", t)) {
    serverTime_ = t;
    applyHeartbeat(r.body);
    heartbeatDone_ = true;
    heartbeatEveryMs_ = heartbeatInterval(nowMs);
    heartbeatAtMs_ = nowMs + heartbeatEveryMs_;
    lastSendUtc_ = in.utc;
    ++heartbeatsOk_;
    if (!limits.empty()) {
      limitsSent_ = true;
      limitsLast_ = limits;
      limitsAtMs_ = nowMs;
    }
    std::string sr;
    chServer_ = jsonString(r.body, "ch_rev", sr);
    uint32_t cv = 1;
    chV_ = chServer_ && jsonU32(r.body, "ch_v", cv) ? cv : 1;
    bool nowV2 = channelsVersion() == 2;
    if (v2 && !nowV2) limitsSent_ = false;     // back from v2: "limits" as the first after start (D111 section 3)
    if (chServer_ && nowV2 != v2) hbNow_ = true;  // another "chd" version: the description at once
    if (!chServer_) {
      chdSent_ = false;  // an older server: nothing is sent; a newer one later gets the description again
    } else {
      chRev_ = sr;
      if (withChd) {
        chdSent_ = true;
        chdLast_ = chArr;
        chdAtMs_ = nowMs;
      } else if (d_.channels) {
        // The server knows channels but lacks this run's description (or a different one): the next heartbeat at
        // once. Not after a heartbeat that carried it: a server that does not store it gets it at the normal pace.
        if (chArr.empty()) chArr = channelsArray();
        if (!chdSent_ || chanRev(chArr) != sr) hbNow_ = true;
      }
    }
    ok(nowMs, r.status);
    if (d_.onHeartbeat) d_.onHeartbeat(r.body);
  } else if (!blockedAnswer(nowMs, r)) {
    authFailed(r.status);
    fail(nowMs, r.status == 200 ? -2 : r.status);
  }
  return Op::Heartbeat;
}

FetchResult SyncClient::fetch(const char* path, uint32_t from, ChunkSink sink, void* ctx) {
  if (!registered_ || !d_.http) return FetchResult();
  return d_.http->get(path, id_, key_, from, sink, ctx);
}

ClaimResult SyncClient::requestClaim(const char* email, bool resend) {
  if (resend && (!email || !email[0])) email = lastEmail_;
  if (!validEmail(email)) return claimResult_ = ClaimResult::Invalid;
  copy(claimEmail_, sizeof(claimEmail_), email);
  resend_ = resend;
  claimRetry_ = false;  // pressed again: at once, a fresh schedule
  claimRetryAtMs_ = 0;
  claimBackoffMs_ = 0;
  return claimResult_ = ClaimResult::Queued;
}

bool SyncClient::unlink() {
  endClaim();
  ycred::CredStore::wipe(lastEmail_, sizeof(lastEmail_));
  claim_ = Claim::None;
  email_[0] = 0;
  claimSentAt_ = 0;
  claimResult_ = ClaimResult::Idle;
  clickSet_ = false;
  fastArmed_ = false;
  return eraseBinding(*d_.kv);
}

Status SyncClient::status(uint64_t nowMs) const {
  Status s;
  s.registered = registered_;
  s.conflict = conflict_;
  s.blocked = blocked_;
  s.claim = claim_;
  copy(s.email, sizeof(s.email), email_);
  if (claim_ == Claim::Pending) copy(s.sentTo, sizeof(s.sentTo), lastEmail_);
  s.heartbeatEveryS = heartbeatEveryMs_ / 1000;
  s.channels = chServer_;
  s.channelsV = (uint8_t)channelsVersion();
  copy(s.channelsRev, sizeof(s.channelsRev), chRev_.c_str());
  s.channelsSent = chdSent_;
  copy(s.deviceId, sizeof(s.deviceId), id_);
  s.serverTimeUtc = serverTime_;
  s.claimSentAt = claimSentAt_;
  s.claimRetryInS = claimRetry_ && claimRetryAtMs_ > nowMs ? (uint32_t)((claimRetryAtMs_ - nowMs + 999) / 1000) : 0;
  s.connected = connected_;
  s.goodLink = goodTiming_ && nowMs - goodSinceMs_ >= kGoodForMs;
  s.lastSendUtc = lastSendUtc_;
  s.unsent = d_.log ? d_.log->unsent() : 0;
  s.retryInS = retryAtMs_ > nowMs ? (uint32_t)((retryAtMs_ - nowMs + 999) / 1000) : 0;
  s.lastStatus = lastStatus_;
  s.claimResult = claimResult_;
  return s;
}

}  // namespace ysync
