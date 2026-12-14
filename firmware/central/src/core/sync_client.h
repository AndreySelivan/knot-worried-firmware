#pragma once
// Server sync (t_sync) logic: key, registration, log batches, heartbeat, claim by e-mail,
// retries with back-off. Protocol: server contract v1, docs/SERVER_API.md; decisions D71-D72.
// Portable: the HTTPS transport, the log and the event sink are interfaces (host tests fake them).
#include <stddef.h>
#include <stdint.h>

#include <string>

#include "channels.h"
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
// Limit: 403 "Limit reached" on claim; Blocked: 403 "Not available" (D102). Claim answers 429 (TooMany),
// 502 (MailNotSent: the e-mail did not go out) and 503 (MailNotSetUp: e-mail is not set up on the server) are told
// apart by the status code only; after them, and after a claim with no answer at all (NoServer: network error,
// timeout), the claim is repeated on its own schedule (kBackoffFirstMs doubling to kBackoffMaxMs). Any other
// answer ends the repeats. New values only at the end (the page maps them by number).
enum class ClaimResult : uint8_t {
  Idle = 0, Queued, Sent, Conflict, Invalid, TooMany, MailNotSent, Failed, Limit, Blocked, MailNotSetUp, NoServer
};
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
  uint32_t claimRetryInS = 0;  // claim got 429 / 502 / 503 or no answer: the next automatic try in (0 = none waiting)
  bool connected = false;     // last request reached the server
  bool goodLink = false;
  uint32_t lastSendUtc = 0;   // last accepted batch or heartbeat
  uint32_t unsent = 0;
  uint32_t retryInS = 0;      // 0 = no back-off now
  int lastStatus = 0;         // HTTP status or negative transport error of the last request
  ClaimResult claimResult = ClaimResult::Idle;
  uint32_t heartbeatEveryS = kHeartbeatMs / 1000;  // period chosen at the last heartbeat
  bool channels = false;      // the server answers "ch_rev" (D108)
  uint8_t channelsV = 0;      // version of "chd" sent now: 2 (the server answers "ch_v":2, D111), 1 (D108), 0 none
  char channelsRev[5] = {};   // the description it stored ("" = none yet)
  bool channelsSent = false;  // it accepted this run's description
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
// "temp_c" (D107): T1 (DS18B20); when no DS18B20 is connected at all, the SHT31/SHT4x enclosure temperature.
// A DS18B20 that is connected but has no reading right now gives null, not the enclosure value.
void pickTemp(uint8_t ds18b20Found, bool t1Valid, int32_t t1Mc, bool shtValid, int32_t shtMc, SensorSnapshot& o);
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

// Sensor channels (D108 docs/SERVER_API_CHANNELS.md; D111 docs/SERVER_API_CHANNELS_V2_DRAFT.md): "chd" description
// and "chv" values. Sent only while the server's heartbeat answers carry "ch_rev" (a server that knows channels);
// otherwise the heartbeat is as in 3.5.11. While the last accepted answer also carries "ch_v" >= 2: "chd" v2, "chv"
// with "o", "lh", and no "sensors" / "limits"; otherwise "chd" v1 for the D108 server, built from the same channels.
constexpr uint8_t kChannelsMax = 32;
constexpr size_t kChanNameLen = ysens::kChanNameMax;  // bytes of UTF-8 (v1: cut to kChanNameLenV1)
constexpr size_t kChanNameLenV1 = 20;
struct ChannelEntry {
  const char* id = "";      // permanent id: "ina1.v", "clamp1.i", "t3", "w1", ...
  char type = 'v';          // v voltage (V), i current (A), t temperature (C), h humidity (%RH), w water
  uint32_t src = 0;         // journal source code of this channel now
  uint8_t decimals = 2;     // of the value: V 2, A 3 (INA226) or 2 (clamp), C and %RH 1
  bool prio = false;        // Priority ("p"): the norm applies, edges are written; current: pump runs
  bool hasLo = false, hasHi = false;  // normal range (sent with Priority only)
  int32_t lo = 0, hi = 0;   // milli-units
  uint32_t shuntUohm = 0;   // INA226 current channels: shunt in micro-ohm ("sh" in milli-ohm); 0 = none
  int32_t onMa = 0, offMa = 0;  // pump thresholds (current channels with Priority)
  bool show = true;         // on the dashboard ("d":0 when false)
  char name[kChanNameLen + 1] = {};  // name from the board's page, "" = default name (table 4.1)
  ysens::ChannelWords words;  // words instead of numbers ("x"), n = 0: none
  bool valid = false;       // value now (false: null)
  int32_t value = 0;        // milli-units; water: 1000 wet, 0 dry
  bool out = false;         // out of norm by the log edges with seq <= lh ("chv.o")
};
struct ChannelsSnapshot {
  uint8_t n = 0;
  uint32_t lh = 0;          // seq of the newest log record when the snapshot was taken ("lh"), 0 = log empty
  ChannelEntry e[kChannelsMax];
};
// The "c" array of "chd" v1 or v2 and its revision (CRC-16/CCITT-FALSE of that text, 4 lower-case hex).
std::string chdArray(const ChannelsSnapshot& s, int version = 2);
std::string chanRev(const std::string& chdArrayText);
// {"r":"<rev>","v":[...]} (+ ,"o":mask with v2): the values in the order of the description.
std::string chvJson(const ChannelsSnapshot& s, const std::string& rev, int version = 2);
std::string jsonUtf8(const char* s);  // JSON string keeping valid UTF-8, broken sequences and controls dropped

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
  void (*channels)(ChannelsSnapshot& out) = nullptr;  // heartbeat "chd" / "chv" (D108); nullptr = never sent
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
  // From the page (via t_sync): send a claim on the next tick, at once (a waiting repeat after 429 / 502 / 503 /
  // no answer is
  // replaced and its schedule starts again). resend: the same link again (server allows it once per 10 min);
  // email "" = the last address of this run.
  ClaimResult requestClaim(const char* email, bool resend = false);
  // Forget the local link state (the e-mail on the Cloud screen). The key, the registration and the
  // log cursor stay; the owner removes the link on the website.
  bool unlink();
  Status status(uint64_t nowMs) const;
  bool goodLink(uint64_t nowMs, const LinkInput& in);  // updates the signal timer
  // "Check now" on the Update screen: a heartbeat on the next tick (registered, station, internet, time).
  void requestHeartbeat() { hbNow_ = true; }
  // Sensors page saved: if the limits (or the channel description, D108) differ from the last ones the server
  // accepted, a heartbeat at once.
  void limitsChanged();
  bool serverKnowsChannels() const { return chServer_; }
  int channelsVersion() const { return !chServer_ ? 0 : chV_ >= 2 ? 2 : 1; }
  const std::string& serverChannelsRev() const { return chRev_; }
  uint32_t heartbeatsOk() const { return heartbeatsOk_; }  // accepted heartbeats in this run
  const std::string& lastHeartbeatBody() const { return lastHbBody_; }  // no key: it travels in a header
  // Firmware download with this device's headers (the key never leaves the client).
  FetchResult fetch(const char* path, uint32_t from, ChunkSink sink, void* ctx);

  // Factory reset and unlink: the local link state in ym-cloud.
  static bool eraseBinding(ykv::KvStore& kv);

  // The device key at begin() (D114): made only when there is none; a key that cannot be read is never replaced.
  enum class KeyState : uint8_t { None, Ok, Created, Unreadable, Malformed, NotSaved };
  KeyState keyState() const { return keyState_; }

 private:
  bool ensureKey();
  void saveClaim();
  // unblocks = false for registration: it only checks the key, so it neither proves nor ends a block (D102).
  void ok(uint64_t nowMs, int status, bool unblocks = true);
  void fail(uint64_t nowMs, int status, bool unblocks = true);
  void authFailed(int status);
  void endClaim();  // the queued claim is done: no repeat, the address wiped
  void repeatClaim(uint64_t nowMs);  // the queued claim waits for its own schedule (1, 2, 4 … 30 min)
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
  KeyState keyState_ = KeyState::None;
  bool registered_ = false;
  bool conflict_ = false;
  bool blocked_ = false;       // ym-cloud/blocked: kept over a restart (one event on entry, one on exit)
  uint32_t serverTime_ = 0;
  Claim claim_ = Claim::None;
  char email_[72] = {};
  char claimEmail_[96] = {};   // queued by the page, plain text, cleared after the final answer
  char lastEmail_[96] = {};    // last address sent in this run (RAM only), for resend
  bool resend_ = false;
  std::string lastHbBody_;     // body of the last heartbeat sent (diagnostics)
  bool hbNow_ = false;         // heartbeat right after a claim, without waiting for the good-link minute
  uint32_t claimSentAt_ = 0;
  bool claimRetry_ = false;      // claimEmail_ waits for claimRetryAtMs_ (after 429 / 502 / 503 / no answer)
  uint64_t claimRetryAtMs_ = 0;
  uint32_t claimBackoffMs_ = 0;  // own schedule, apart from the register / log / heartbeat pause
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
  // Channels (D108).
  bool chServer_ = false;        // the last accepted heartbeat answer had "ch_rev"
  uint32_t chV_ = 1;             // and its "ch_v" (1 without the field), D111
  std::string chRev_;            // its value: the description the server stored
  bool chdSent_ = false;         // the server accepted a heartbeat with "chd" in this run
  std::string chdLast_;          // its "c" text
  uint64_t chdAtMs_ = 0;         // and when
  std::string channelsArray();   // current "c" text in the version sent now ("" without a source)
};

}  // namespace ysync
