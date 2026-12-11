#pragma once
// Firmware update from the server (update contract v1, docs/SERVER_API.md; decisions D89-D94).
// Reads the "update" object of the heartbeat answer, waits for a safe moment, downloads the signed file over the
// HTTPS transport into the spare OTA partition through the same pipeline as the page upload (core/ota_stream),
// remembers failures and rolled-back versions, and decides when a new firmware is confirmed or rolled back.
// Portable: the transport, flash, hashes and the device conditions are passed in (host tests fake them).
#include <stddef.h>
#include <stdint.h>

#include <string>

#include "kv_store.h"
#include "ota_stream.h"
#include "sync_client.h"

namespace yota {

constexpr uint32_t kStationStableMs = 5UL * 60 * 1000;  // station connected without a break
constexpr int8_t kMinRssi = -75;                        // dBm
constexpr uint32_t kPumpQuietMs = 2UL * 60 * 1000;      // since the last pump run ended
constexpr uint32_t kMinUptimeMs = 10UL * 60 * 1000;     // since start
constexpr uint32_t kRetryMs = 60UL * 60 * 1000;         // after a failed attempt
constexpr uint8_t kMaxFails = 3;                        // per version; then the version is marked bad (D96)
constexpr uint32_t kPauseMs = 10UL * 60 * 1000;         // after a download stopped because a condition was lost
constexpr uint32_t kCheckEveryMs = 1000;                // conditions re-checked during the download
constexpr uint8_t kResumes = 2;                         // broken connection: continue with Range this many times
constexpr size_t kBadMax = 4;                           // rolled-back versions remembered
constexpr uint32_t kSelfTestDeadlineMs = 120000;        // self-test must pass by then (D64)
constexpr uint32_t kHeartbeatWindowMs = 10UL * 60 * 1000;  // first heartbeat after an update from the server
// Heartbeat "ota" report (D98): sent until the server answers "ota_ack" = its version; without ota_ack at least
// kReportMinSent accepted heartbeats and kReportHoldS (server clock) since the first one; a new state replaces it.
constexpr uint8_t kReportMinSent = 3;
constexpr uint32_t kReportHoldS = 24UL * 60 * 60;

// "update" object of the heartbeat answer.
struct Offer {
  bool present = false;  // the answer had an "update" object
  bool available = false, allowed = false;
  char version[17] = {};
  uint32_t size = 0;
  bool hasSha = false;
  uint8_t sha256[32] = {};
  char url[100] = {};
};
bool parseOffer(const std::string& heartbeatAnswer, Offer& out);  // false: no "update" object
// The download path: "/..." or "https://<host of base>/..."; false for anything else.
bool offerPath(const char* url, const char* base, char* path, size_t cap);

// Heartbeat "ota" state.
enum class State : uint8_t { Idle = 0, Downloading, Applied, Confirmed, RolledBack, Rejected, Failed };
const char* stateName(State s);

// "reason" for state failed (rejected uses the OTA_REJECTED codes 1-12, rolled_back the codes below).
enum FailReason : int32_t {
  FAIL_CONNECT = 20,  // no HTTP answer (DNS, TLS, timeout)
  FAIL_HTTP = 21,     // answer other than 200 / 206 (403: not allowed for this device)
  FAIL_BROKEN = 22,   // connection broke and could not be continued
  FAIL_URL = 23,      // url is not a path on the update server
  FAIL_REBOOT = 24,   // the central restarted during the download (watchdog, power): counted at the next start
};
enum RollbackReason : int32_t {
  RB_SELF_TEST = 1,      // self-test did not pass within 120 s
  RB_NO_HEARTBEAT = 2,   // station up, but no heartbeat accepted within 10 min
  RB_DID_NOT_START = 3,  // the new firmware never confirmed itself (crash or power loss): bootloader went back
};

// Safe moment: all conditions at once (bits set = not met).
enum Unsafe : uint32_t {
  U_STATION = 1u << 0,         // station not connected
  U_STATION_STABLE = 1u << 1,  // connected less than 5 min without a break
  U_RSSI = 1u << 2,            // signal weaker than -75 dBm
  U_TIME = 1u << 3,            // time not confirmed (trust 0)
  U_PUMP = 1u << 4,            // a pump runs
  U_PUMP_RECENT = 1u << 5,     // the last pump run ended less than 2 min ago
  U_WATER = 1u << 6,           // bilge water
  U_UPTIME = 1u << 7,          // less than 10 min since start
  U_LOG = 1u << 8,             // the event log is being written (checked at the start only, D91)
  U_MANUAL = 1u << 9,          // a page upload runs
};
struct SafeInput {
  bool staConnected = false;
  uint32_t staUpMs = 0;      // since the station connected (no break)
  int8_t rssi = 0;
  uint8_t timeTrust = 0;
  bool pumpRunning = false;  // any channel
  uint32_t pumpIdleMs = 0;   // since the last run ended (since start if none)
  bool wet = false;          // water detected; no sensor / dry = false
  uint32_t uptimeMs = 0;
  bool logWriting = false;
  bool manualUpload = false;
};
uint32_t unsafeMask(const SafeInput& in, bool starting);
std::string unsafeText(uint32_t mask);  // "pump running, weak signal"

// Why nothing is downloaded right now (page, serial).
enum class Wait : uint8_t {
  None = 0,      // downloading / just installed
  NoAnswer,      // no heartbeat answer yet, or the server sends no "update" object
  NoUpdate,      // available false
  NotNewer,      // offered version not higher than the running one
  Bad,           // rolled back earlier: only a newer version is installed automatically
  TooManyFails,  // 3 failures for this version (marked bad since 3.5.2, so normally Bad is shown)
  NotAllowed,    // owner has not pressed "Update now" / no auto-update
  RetryLater,    // failed less than an hour ago
  Paused,        // stopped because a condition was lost; resumes after a pause
  Unsafe,        // conditions (see unsafe)
};
const char* waitText(Wait w);

struct NetStatus {
  Offer offer;
  Wait wait = Wait::NoAnswer;
  uint32_t unsafe = 0;
  State state = State::Idle;
  char stateVersion[17] = {};
  int32_t reason = 0;
  uint8_t fails = 0;           // failures of the offered version
  uint32_t retryInS = 0;
  uint32_t received = 0, total = 0;  // download progress
  char bad[kBadMax * 17] = {}; // "3.5.1,3.5.2"
  bool reportOpen = true;      // "ota" still goes into every heartbeat
  uint8_t reportSent = 0;      // accepted heartbeats that carried it
  bool reportAcked = false;    // closed by ota_ack (not by time)
};

struct NetDeps {
  ykv::KvStore* kv = nullptr;       // main NVS, namespace ym-ota
  const char* running = "";
  const char* base = "";            // server base URL (for absolute urls of the same host)
  // Download with the device headers (SyncClient::fetch on the device).
  ysync::FetchResult (*fetch)(const char* path, uint32_t from, ysync::ChunkSink sink, void* sinkCtx, void* ctx) = nullptr;
  void* fetchCtx = nullptr;
  StreamConfig stream;              // flash, image hash, signature and image checks
  Hasher* fileHash = nullptr;       // SHA-256 of the whole file, compared with the offer
  void (*conditions)(SafeInput& out, void* ctx) = nullptr;
  void* condCtx = nullptr;
  uint64_t (*clockMs)() = nullptr;  // monotonic ms (conditions during the download)
  void (*event)(uint8_t type, int32_t value) = nullptr;  // OTA_STARTED / OTA_REJECTED / OTA_APPLIED
};

enum class Result : uint8_t { None, Waiting, Installed, Failed, Paused };

class NetUpdate {
 public:
  // Loads the remembered state. A pending update from the server that is not the running version means
  // the bootloader went back: that version is marked bad (rolled_back, reason 3).
  bool begin(const NetDeps& d);
  void setOffer(const Offer& o) { offer_ = o; }
  // Checks the offer and the conditions; may run one whole download (blocking). Call every few seconds.
  Result tick(uint64_t nowMs);
  NetStatus status(uint64_t nowMs) const;
  std::string otaJson() const;  // heartbeat "ota": {"state","version","reason"}
  // For the heartbeat body: otaJson() while the report is open, else "" (no "ota": the server keeps the last).
  std::string heartbeatOta();
  // Accepted heartbeat answer: counts the report it carried, reads "ota_ack" and "server_time_utc".
  void onHeartbeatAnswer(const std::string& answer);

  // This run is a firmware installed from the server and not confirmed yet.
  bool pendingFromServer() const { return pendingServer_; }
  void confirmed();                 // the new firmware passed: state confirmed
  void rollingBack(int32_t reason); // before the rollback restart: version marked bad, state rolled_back
  bool isBad(const char* version) const;

 private:
  Result download(uint64_t nowMs);
  Result failWith(State st, int32_t reason, uint64_t nowMs);
  void countFail(const char* version);  // +1 failure for version; at kMaxFails the version is marked bad
  void clearTry();
  void setState(State st, const char* version, int32_t reason);
  void saveReport();
  std::string reportKey() const;
  void markBad(const char* version);
  void loadFails();
  static bool sink(const uint8_t* d, size_t n, void* ctx);

  NetDeps d_;
  Offer offer_;
  OtaStream stream_;
  State state_ = State::Idle;
  char stateVer_[17] = {};
  int32_t reason_ = 0;
  char bad_[kBadMax * 17] = {};
  char failVer_[17] = {};
  uint8_t fails_ = 0;
  bool failedThisRun_ = false;
  uint64_t lastFailMs_ = 0;
  bool paused_ = false;
  uint64_t pausedMs_ = 0;
  Wait wait_ = Wait::NoAnswer;
  uint32_t unsafe_ = 0;
  bool pendingServer_ = false;
  char tryVer_[17] = {};  // download started for this version and not finished in this run (NVS, D96)
  uint8_t tries_ = 0;
  // "ota" report (NVS: rep_n, rep_t, rep_ack)
  uint8_t repSent_ = 0;     // accepted heartbeats that carried the current state
  uint32_t repFirstUtc_ = 0; // server time of the first of them
  uint8_t repDone_ = 0;     // 0 open, 1 acknowledged by the server, 2 closed after kReportHoldS
  uint32_t repSeq_ = 0;     // RAM: changes with every new state
  uint32_t sentSeq_ = 0;    // RAM: report carried by the heartbeat in flight
  bool sentPending_ = false;
  // download in progress
  bool downloading_ = false;
  uint32_t got_ = 0, limit_ = 0;
  uint64_t checkMs_ = 0;
  uint32_t lostMask_ = 0;
  bool offerMismatch_ = false;
};

// Confirmation of a new firmware (D64, D92). Page uploads: self-test (with network) within 120 s. Updates from
// the server also need, while the station is up, one accepted heartbeat within 10 min; with no station (or sending
// off) for those 10 min the self-test is enough.
struct ConfirmInput {
  bool selfTestOk = false;   // required checks passed and the network (station or AP) is up
  uint32_t uptimeMs = 0;
  bool staConnected = false;
  bool syncOn = false;
  uint32_t heartbeatsOk = 0;
};
enum class Verdict : uint8_t { Wait, Confirm, Rollback };
class Confirmer {
 public:
  explicit Confirmer(bool fromServer) : server_(fromServer) {}
  Verdict step(const ConfirmInput& in, int32_t& reason);
  bool selfTestPassed() const { return selfOk_; }

 private:
  bool server_;
  bool selfOk_ = false;
  bool staSeen_ = false;
};

// Why a new firmware was not confirmed, for the page only (D110). The server keeps getting the codes RB_* above;
// these texts are not sent. Conditions still missing (bits 0-3 and 7 as in the self-test mask, then network and
// the first heartbeat after an update from the server):
enum PendingBit : uint32_t {
  PB_NVS = 1u << 0,
  PB_NVS_SEC = 1u << 1,
  PB_LOG = 1u << 2,
  PB_TASKS = 1u << 3,
  PB_FORCED = 1u << 7,
  PB_NETWORK = 1u << 8,
  PB_HEARTBEAT = 1u << 9,
};
// How the run of the unconfirmed firmware ended, from the reset reason seen by the firmware that started next.
enum class RunEnd : uint8_t { Unknown, PowerLost, Brownout, Crash, Watchdog, Restart, ResetButton, Usb };
std::string pendingText(uint32_t mask);  // "Wi-Fi (station or access point), first heartbeat accepted"; "" if 0
// reason: RB_*; checked: the firmware stored its conditions at least once (its first self-test at 10 s);
// restartWhy: the reason of a restart asked by the firmware itself (Restart), may be empty.
std::string rollbackNote(int32_t reason, RunEnd end, bool checked, uint32_t pendingMask, const char* restartWhy);

}  // namespace yota
