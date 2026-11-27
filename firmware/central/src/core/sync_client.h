#pragma once
// Server sync (t_sync) logic: key, registration, log batches, heartbeat, claim by e-mail,
// retries with back-off. Protocol: server contract v1, docs/SERVER_API.md; decisions D71-D72.
// Portable: the HTTPS transport, the log and the event sink are interfaces (host tests fake them).
#include <stddef.h>
#include <stdint.h>

#include <string>

#include "cred_store.h"
#include "kv_store.h"

namespace ysync {

constexpr const char* kDefaultUrl = "https://boat.selivanoff.com";
constexpr size_t kBatchMax = 200;               // records per batch
constexpr int8_t kGoodRssi = -75;               // dBm
constexpr uint32_t kGoodForMs = 60000;          // signal good this long
constexpr uint32_t kHeartbeatMs = 5UL * 60 * 1000;
// Faster heartbeat while a link e-mail waits for the owner (D87): every 30 s while claim_pending and for 5 min
// after the Link button, for at most 15 min in a row; normal period as soon as the server says linked.
constexpr uint32_t kHeartbeatFastMs = 30UL * 1000;
constexpr uint32_t kFastAfterClaimMs = 5UL * 60 * 1000;
constexpr uint32_t kFastMaxMs = 15UL * 60 * 1000;
constexpr uint32_t kBackoffFirstMs = 60UL * 1000;
constexpr uint32_t kBackoffMaxMs = 30UL * 60 * 1000;
// 403 {"detail":"Not available"}: the server refuses this device or e-mail (D102). The server is reachable;
// automatic requests wait this long between tries; the Link button still sends at once.
constexpr uint32_t kBlockedRetryMs = 6UL * 60 * 60 * 1000;
constexpr size_t kIdMaxLen = 23;                // device_id "YM-" + 12 hex (from the MAC)
constexpr size_t kKeyHexLen = 64;               // key: 32 random bytes, hex

// Result of one HTTPS request. status < 0: no HTTP answer (DNS, TLS, timeout, ...).
struct HttpResult {
  int status = -1;
  std::string body;
};

// Download in chunks (firmware file, update contract v1). sink returns false to stop reading.
using ChunkSink = bool (*)(const uint8_t* d, size_t n, void* ctx);
struct FetchResult {
  int status = -1;        // HTTP status (200, 206, 403 ...) or negative transport error
  bool complete = false;  // the whole body arrived (Content-Length reached, or clean end without one)
  uint32_t bytes = 0;     // body bytes passed to the sink
};

class Transport {
 public:
  virtual ~Transport() = default;
  // POST JSON to path (e.g. "/api/v1/device/log") with headers X-Device-Id / X-Device-Key.
  // key "" = no key header (registration).
  virtual HttpResult post(const char* path, const char* deviceId, const char* key, const std::string& json) = 0;
  // GET path with the device headers; from > 0 adds "Range: bytes=<from>-". Body bytes go to sink.
  virtual FetchResult get(const char*, const char*, const char*, uint32_t, ChunkSink, void*) { return FetchResult(); }
};

class LogSource {
 public:
  virtual ~LogSource() = default;
  virtual uint32_t epoch() = 0;
  virtual uint32_t sentSeq() = 0;
  virtual uint32_t unsent() = 0;
  virtual uint8_t usedPct() = 0;  // log fill, % of its maximum size
  // Up to max packed 32-byte records with seq > afterSeq, oldest first. Returns the count;
  // firstSeq / lastSeq are the seq of the first and last record returned.
  virtual size_t read(uint32_t afterSeq, size_t max, uint8_t* out, uint32_t& firstSeq, uint32_t& lastSeq) = 0;
  virtual bool markSent(uint32_t seq) = 0;
};

// What t_sync knows about the network right now.
struct LinkInput {
  bool staConnected = false;
  int8_t rssi = 0;
  bool internet = false;   // the server name resolves
  uint8_t timeTrust = 0;   // 0..2; requests only with 1 or 2
  uint32_t utc = 0;
  uint32_t uptimeS = 0;
};

// Link state: from claim answers and heartbeat (linked / claim_pending). Pending = link e-mail sent.
enum class Claim : uint8_t { None = 0, Pending = 1, Linked = 2 };
// Limit: 403 "Limit reached" on claim; Blocked: 403 "Not available" (D102). New values only at the end
// (the page maps them by number).
enum class ClaimResult : uint8_t { Idle = 0, Queued, Sent, Conflict, Invalid, TooMany, MailFailed, Failed, Limit, Blocked };
enum class Op : uint8_t { None = 0, Register, Claim, Batch, Heartbeat };

struct Status {
  bool registered = false;     // the server answered registered / known in this run
  bool conflict = false;       // 409: linked to an account with another key
  bool blocked = false;        // 403 "Not available": the server refuses this device or e-mail (D102)
  Claim claim = Claim::None;
  char email[72] = {};        // masked, "e***@domain"
  char sentTo[96] = {};       // while pending: the address as typed in this run (RAM only, D87), else ""
  char deviceId[kIdMaxLen + 1] = {};
  uint32_t serverTimeUtc = 0;  // from the last heartbeat
  uint32_t claimSentAt = 0;    // utc of the last link e-mail (0 = none)
  uint32_t limitUntil = 0;     // utc when a new e-mail may be sent after 429 (0 = no limit known)
  bool connected = false;     // last request reached the server
  bool goodLink = false;
  uint32_t lastSendUtc = 0;   // last accepted batch or heartbeat
  uint32_t unsent = 0;
  uint32_t retryInS = 0;      // 0 = no back-off now
  int lastStatus = 0;         // HTTP status or negative transport error of the last request
  ClaimResult claimResult = ClaimResult::Idle;
  uint32_t heartbeatEveryS = kHeartbeatMs / 1000;  // period chosen at the last heartbeat
};

// Current readings for the heartbeat "sensors" object (D80): the same smoothed values the log uses. has* false
// = the sensor is not connected (null). Read at send time only; never logged or stored.
struct SensorSnapshot {
  bool hasWater = false, wet = false;
  bool hasPump = false, pumpOn = false;
  bool hasCurrent = false;
  int32_t currentMa = 0;
  bool hasVoltage = false;
  int32_t voltageMv = 0;
  bool hasTemp = false;
  int32_t tempMc = 0;
  bool hasHumidity = false;
  int32_t humidityMilli = 0;
};
// {"water":"dry"|"water"|null,"pump":"off"|"on"|null,"current_a":n|null,"voltage_v":n|null,"temp_c":n|null,
//  "humidity_pct":n|null}; current and voltage with 2 decimals, temperature and humidity with 1.
std::string sensorsJson(const SensorSnapshot& s);
std::string milliText(int32_t milli, int decimals);  // 12345, 2 -> "12.35"

// Heartbeat "limits" object (D105): alarm thresholds and channel names from the current settings. Sent in the first
// accepted heartbeat after start, when its text changes (Sensors page, serial, a sensor connected or gone) and
// again every 6 hours; other heartbeats leave it out (the server keeps the last one it received).
constexpr uint32_t kLimitsRefreshMs = 6UL * 60 * 60 * 1000;
constexpr uint8_t kLimitsMaxTemps = 8;
struct LimitsSnapshot {
  bool hasVolt = false;          // V1 connected
  int32_t vLowMv = 0, vHighMv = 0;
  uint8_t temps = 0;             // connected temperature sensors
  uint8_t tempCh[kLimitsMaxTemps] = {};  // their channel numbers, 1..8
  int32_t tLowC10 = 0, tHighC10 = 0;     // one pair for all channels, 0.1 C
};
// {"v_low":n,"v_high":n,"temps":[{"ch":n,"name":"Tn","low":n,"high":n}]}: voltage with 2 decimals, temperature
// with 1; v_low / v_high without V1, "temps" without temperature sensors ({} when nothing is connected).
std::string limitsJson(const LimitsSnapshot& l);

struct Deps {
  ykv::KvStore* kv = nullptr;          // main NVS: ym-cloud/*
  ycred::CredStore* creds = nullptr;   // CRED_SERVER_TOKEN = the device key
  Transport* http = nullptr;
  LogSource* log = nullptr;
  void (*random)(uint8_t* buf, size_t n) = nullptr;
  void (*event)(uint8_t type, int32_t value) = nullptr;  // SERVER_CONNECTED / LOST / BLOCKED / UNBLOCKED
  const char* deviceId = "";  // "YM-" + 12 hex from the MAC; sent in lower case
  const char* fw = "";
  void (*sensors)(SensorSnapshot& out) = nullptr;  // heartbeat snapshot; nullptr = all null
  void (*limits)(LimitsSnapshot& out) = nullptr;   // heartbeat "limits"; nullptr = never sent
  // Update contract v1: heartbeat "ota" object (JSON text, "" = leave it out) and the answer of each accepted
  // heartbeat (its "update" object is read by core/net_update).
  std::string (*otaJson)() = nullptr;
  void (*onHeartbeat)(const std::string& body) = nullptr;
};

bool validEmail(const char* e);
void maskEmail(const char* e, char* out, size_t cap);  // "john@example.com" -> "j***@example.com"
std::string base64(const uint8_t* p, size_t n);
// Minimal reader for flat JSON answers: value of "key" as text (strings unescaped) / number.
bool jsonString(const std::string& j, const char* key, std::string& out);
bool jsonU32(const std::string& j, const char* key, uint32_t& out);
bool jsonBool(const std::string& j, const char* key, bool& out);

class SyncClient {
 public:
  // Loads the key; creates it once (kept by unlink and factory reset). Registers once per run.
  bool begin(const Deps& d);
  // Does at most one request. Call often (every second or so) from t_sync.
  Op tick(uint64_t nowMs, const LinkInput& in);
  // From the page (via t_sync): send a claim on the next tick. resend: the same link again
  // (server allows it once per 10 min); email "" = the last address of this run.
  ClaimResult requestClaim(const char* email, bool resend = false);
  // Forget the local link state (the e-mail on the Cloud screen). The key, the registration and the
  // log cursor stay; the owner removes the link on the website.
  bool unlink();
  Status status(uint64_t nowMs) const;
  bool goodLink(uint64_t nowMs, const LinkInput& in);  // updates the signal timer
  // "Check now" on the Update screen: a heartbeat on the next tick (registered, station, internet, time).
  void requestHeartbeat() { hbNow_ = true; }
  // Sensors page saved: if the limits differ from the last ones the server accepted, a heartbeat at once.
  void limitsChanged();
  uint32_t heartbeatsOk() const { return heartbeatsOk_; }  // accepted heartbeats in this run
  const std::string& lastHeartbeatBody() const { return lastHbBody_; }  // no key: it travels in a header
  // Firmware download with this device's headers (the key never leaves the client).
  FetchResult fetch(const char* path, uint32_t from, ChunkSink sink, void* ctx);

  // Factory reset and unlink: the local link state in ym-cloud.
  static bool eraseBinding(ykv::KvStore& kv);

 private:
  bool ensureKey();
  void saveClaim();
  // unblocks = false for registration: it only checks the key, so it neither proves nor ends a block (D102).
  void ok(uint64_t nowMs, int status, bool unblocks = true);
  void fail(uint64_t nowMs, int status, bool unblocks = true);
  void authFailed(int status);
  bool blockedAnswer(uint64_t nowMs, const HttpResult& r);  // 403 "Not available": enters the blocked state
  void unblock(int status);                                 // any other HTTP answer leaves it
  void applyHeartbeat(const std::string& body);
  uint32_t heartbeatInterval(uint64_t nowMs);

  Op doRegister(uint64_t nowMs, const LinkInput& in);
  Op doClaim(uint64_t nowMs, const LinkInput& in);
  Op doBatch(uint64_t nowMs, const LinkInput& in);
  Op doHeartbeat(uint64_t nowMs, const LinkInput& in);

  Deps d_;
  char id_[kIdMaxLen + 1] = {};
  char key_[kKeyHexLen + 1] = {};
  bool registered_ = false;
  bool conflict_ = false;
  bool blocked_ = false;       // ym-cloud/blocked: kept over a restart (one event on entry, one on exit)
  uint32_t serverTime_ = 0;
  Claim claim_ = Claim::None;
  char email_[72] = {};
  char claimEmail_[96] = {};   // queued by the page, plain text, cleared after the request
  char lastEmail_[96] = {};    // last address sent in this run (RAM only), for resend
  bool resend_ = false;
  std::string lastHbBody_;     // body of the last heartbeat sent (diagnostics)
  bool hbNow_ = false;         // heartbeat right after a claim, without waiting for the good-link minute
  uint32_t claimSentAt_ = 0;
  uint32_t limitUntil_ = 0;
  ClaimResult claimResult_ = ClaimResult::Idle;
  bool connected_ = false;
  int lastStatus_ = 0;
  uint32_t lastSendUtc_ = 0;
  uint64_t goodSinceMs_ = 0;
  bool goodTiming_ = false;
  uint64_t retryAtMs_ = 0;
  uint32_t backoffMs_ = 0;
  uint64_t heartbeatAtMs_ = 0;   // next heartbeat due
  uint32_t heartbeatEveryMs_ = kHeartbeatMs;
  bool clickSet_ = false;        // the Link button was answered with email_sent in this run
  uint64_t clickAtMs_ = 0;
  bool fastArmed_ = false;       // a fast-heartbeat stretch is running since fastFromMs_
  uint64_t fastFromMs_ = 0;
  bool heartbeatDone_ = false;
  uint32_t heartbeatsOk_ = 0;
  bool limitsSent_ = false;      // the server accepted a heartbeat with "limits" in this run
  std::string limitsLast_;       // its text
  uint64_t limitsAtMs_ = 0;      // and when
};

}  // namespace ysync
