// Firmware update from the server (core/net_update + core/ota_stream + core/sync_client) against a fake server
// that follows the update contract v1 (docs/SERVER_API.md): offers, conditions, download with Range, signature,
// versions, SHA-256, failures, pauses, rollback and the list of bad versions.
#include <cstring>
#include <string>
#include <vector>

#include "core/cred_store.h"
#include "core/log_types.h"
#include "core/net_update.h"
#include "core/ota_stream.h"
#include "core/sync_client.h"
#include "mem_kv_store.h"
#include "sha256_ref.h"
#include "test.h"

using namespace yota;
using ysync::FetchResult;

namespace {

const char* kRunning = "3.5.0";
const char* kBase = "https://boat.example.com";

// ---------- signed files ----------

void fakeSign(const uint8_t* d, size_t n, uint8_t key, uint8_t sig[64]) {
  uint8_t x = 0;
  for (size_t i = 0; i < n; ++i) x ^= d[i];
  for (int i = 0; i < 64; ++i) sig[i] = (uint8_t)(x + i + key * 3 + 1);
}
int32_t fakeVerify(uint8_t key, const uint8_t* d, size_t n, const uint8_t sig[64], void*) {
  if (key != 0) return REJ_KEY;
  uint8_t want[64];
  fakeSign(d, n, key, want);
  return memcmp(want, sig, 64) == 0 ? REJ_NONE : REJ_SIGNATURE;
}
bool imageOk(const uint8_t* head, size_t len, void*) { return len >= kImageHead && head[0] == 0xE9; }

struct File {
  std::vector<uint8_t> bytes;
  std::string shaHex;  // of the whole file
  uint32_t imageSize = 0;
  uint8_t imageSha[32] = {};
};

std::string hex(const uint8_t* p, size_t n) {
  static const char* k = "0123456789abcdef";
  std::string o;
  for (size_t i = 0; i < n; ++i) {
    o += k[p[i] >> 4];
    o += k[p[i] & 15];
  }
  return o;
}

// version: in the manifest. Options break one thing after signing.
File makeFile(const char* version, bool badSig = false, bool badImage = false, uint32_t imageSize = 6000) {
  std::vector<uint8_t> img(imageSize);
  for (uint32_t i = 0; i < imageSize; ++i) img[i] = (uint8_t)(i * 7 + 3);
  img[0] = 0xE9;
  Manifest m;
  m.format = kFormat;
  m.keyId = 0;
  strncpy(m.project, kProject, 16);
  strncpy(m.version, version, 16);
  m.size = imageSize;
  Sha256Ref::of(img.data(), img.size(), m.sha256);
  File f;
  f.imageSize = imageSize;
  memcpy(f.imageSha, m.sha256, 32);
  uint8_t raw[kManifestSize];
  packManifest(m, raw);
  fakeSign(raw, kSignedSize, 0, raw + 96);
  if (badSig) raw[100] ^= 0x55;
  if (badImage) img[imageSize / 2] ^= 1;  // differs from the signed SHA-256
  f.bytes.assign(raw, raw + kManifestSize);
  f.bytes.insert(f.bytes.end(), img.begin(), img.end());
  uint8_t h[32];
  Sha256Ref::of(f.bytes.data(), f.bytes.size(), h);
  f.shaHex = hex(h, 32);
  return f;
}

// ---------- fakes ----------

struct FakeFlash : FlashSink {
  std::vector<uint8_t> data;
  bool begun = false, ended = false, aborted = false;
  uint32_t size = 0;
  int begins = 0;
  bool begin(uint32_t s) override {
    begun = true;
    ended = aborted = false;
    size = s;
    data.clear();
    ++begins;
    return true;
  }
  bool write(const uint8_t* d, size_t n) override {
    data.insert(data.end(), d, d + n);
    return true;
  }
  bool end() override {
    ended = data.size() == size;
    return ended;
  }
  void abort() override {
    aborted = true;
    begun = false;
  }
};

// Server double for the update contract v1.
struct UpdServer : ysync::Transport {
  File file;
  std::string offerVersion = "3.5.1";
  bool hasUpdate = true;     // "update" object present
  bool available = true, allowed = true;
  std::string url;           // "" = /api/v1/device/firmware/<offerVersion>
  std::string shaOverride;   // announced sha256 if not empty
  int64_t sizeOverride = -1; // announced size
  bool getAllowed = true;    // false: GET answers 403 (owner withdrew the permission)
  int breakAfter = -1;       // >= 0: the next GET stops after this many body bytes (complete = false)
  int breakAlways = -1;      // every GET stops after this many body bytes
  bool noConnect = false;
  std::string otaAck;        // "ota_ack" in the heartbeat answer if not empty
  bool echoAck = false;      // answer ota_ack = the version of the "ota" just received (future server)
  std::vector<std::string> hbBodies;
  std::vector<uint32_t> ranges;  // "from" of each GET
  std::vector<std::string> getPaths, getIds, getKeys;
  uint32_t now = 1790000000;
  // Called after each body chunk (the test flips a condition mid-download).
  void (*onChunk)(uint32_t delivered) = nullptr;

  ysync::HttpResult post(const char* path, const char*, const char* key, const std::string& json) override {
    ysync::HttpResult r;
    r.status = 200;
    if (!strcmp(path, "/api/v1/device/register")) {
      r.body = "{\"status\":\"registered\"}";
      return r;
    }
    if (!key || !key[0]) {
      r.status = 401;
      return r;
    }
    if (!strcmp(path, "/api/v1/device/heartbeat")) {
      hbBodies.push_back(json);
      r.body = "{\"server_time_utc\":" + std::to_string(now);
      if (hasUpdate) {
        if (!available) {
          r.body += ",\"update\":{\"available\":false}";
        } else {
          std::string u = url.empty() ? "/api/v1/device/firmware/" + offerVersion : url;
          r.body += ",\"update\":{\"available\":true,\"allowed\":" + std::string(allowed ? "true" : "false") +
                    ",\"version\":\"" + offerVersion + "\",\"size\":" +
                    std::to_string(sizeOverride >= 0 ? sizeOverride : (int64_t)file.bytes.size()) + ",\"sha256\":\"" +
                    (shaOverride.empty() ? file.shaHex : shaOverride) + "\",\"url\":\"" + u + "\"}";
        }
      }
      std::string ack = otaAck;
      size_t o = json.find("\"ota\":{");
      if (echoAck && o != std::string::npos) {
        size_t v = json.find("\"version\":\"", o) + 11;
        ack = json.substr(v, json.find('"', v) - v);
      }
      if (!ack.empty()) r.body += ",\"ota_ack\":\"" + ack + "\"";
      r.body += ",\"linked\":true}";
      return r;
    }
    r.status = 404;
    return r;
  }

  FetchResult get(const char* path, const char* id, const char* key, uint32_t from, ysync::ChunkSink sink,
                  void* ctx) override {
    getPaths.push_back(path);
    getIds.push_back(id ? id : "");
    getKeys.push_back(key ? key : "");
    ranges.push_back(from);
    FetchResult r;
    if (noConnect) return r;  // -1
    if (!id || !id[0] || !key || !key[0]) {
      r.status = 401;
      return r;
    }
    if (std::string(path) != "/api/v1/device/firmware/" + offerVersion) {
      r.status = 404;
      return r;
    }
    if (!getAllowed || !allowed) {
      r.status = 403;
      return r;
    }
    r.status = from ? 206 : 200;
    int limit = breakAfter >= 0 ? breakAfter : breakAlways;
    breakAfter = -1;
    size_t pos = from;
    while (pos < file.bytes.size()) {
      size_t n = file.bytes.size() - pos < 512 ? file.bytes.size() - pos : 512;
      if (limit >= 0 && r.bytes + n > (size_t)limit) n = (size_t)limit - r.bytes;
      if (n == 0) return r;  // connection broken: complete stays false
      if (!sink(&file.bytes[pos], n, ctx)) return r;
      pos += n;
      r.bytes += (uint32_t)n;
      if (onChunk) onChunk((uint32_t)pos);
    }
    r.complete = true;
    return r;
  }
};

struct NoLog : ysync::LogSource {
  uint32_t epoch() override { return 1; }
  uint32_t sentSeq() override { return 0; }
  uint32_t unsent() override { return 0; }
  uint8_t usedPct() override { return 1; }
  size_t read(uint32_t, size_t, uint8_t*, uint32_t&, uint32_t&) override { return 0; }
  bool markSent(uint32_t) override { return true; }
};

uint64_t g_ms = 0;
uint64_t clockMs() { return g_ms += 250; }  // time passes while the download runs
std::vector<std::pair<uint8_t, int32_t>> g_events;
void onEvent(uint8_t t, int32_t v) { g_events.push_back({t, v}); }
size_t countEvents(uint8_t t) {
  size_t n = 0;
  for (auto& e : g_events) n += e.first == t;
  return n;
}
void rnd(uint8_t* b, size_t n) {
  for (size_t i = 0; i < n; ++i) b[i] = (uint8_t)(i * 31 + 5);
}

struct Rig;
Rig* g_rig = nullptr;

struct Rig {
  MemKvStore kv, secKv;
  ycred::CredStore creds{secKv};
  NoLog log;
  UpdServer srv;
  ysync::SyncClient cli;
  FakeFlash flash;
  Sha256Ref imgHash, fileHash;
  NetUpdate upd;
  SafeInput safe;
  const char* running = kRunning;

  Rig() {
    g_rig = this;
    g_events.clear();
    g_ms = 20 * 60 * 1000;  // 20 min since start
    creds.begin();
    srv.file = makeFile("3.5.1");
    safe.staConnected = true;
    safe.staUpMs = 15 * 60 * 1000;
    safe.rssi = -60;
    safe.timeTrust = 2;
    safe.pumpIdleMs = 60 * 60 * 1000;
    safe.uptimeMs = 20 * 60 * 1000;
    ysync::Deps d;
    d.kv = &kv;
    d.creds = &creds;
    d.http = &srv;
    d.log = &log;
    d.random = rnd;
    d.deviceId = "YM-A1B2C3D4E5F6";
    d.fw = kRunning;
    d.otaJson = []() { return g_rig->upd.heartbeatOta(); };
    d.onHeartbeat = [](const std::string& body) {
      Offer o;
      parseOffer(body, o);
      g_rig->upd.setOffer(o);
      g_rig->upd.onHeartbeatAnswer(body);
    };
    CHECK(cli.begin(d));
    startUpd();
  }
  void startUpd() {
    NetDeps n;
    n.kv = &kv;
    n.running = running;
    n.base = kBase;
    n.fetch = [](const char* path, uint32_t from, ysync::ChunkSink s, void* sc, void* ctx) {
      return static_cast<Rig*>(ctx)->cli.fetch(path, from, s, sc);
    };
    n.fetchCtx = this;
    n.stream.partitionSize = 0x300000;
    n.stream.verify = fakeVerify;
    n.stream.imageOk = imageOk;
    n.stream.flash = &flash;
    n.stream.hash = &imgHash;
    n.fileHash = &fileHash;
    n.conditions = [](SafeInput& out, void* ctx) { out = static_cast<Rig*>(ctx)->safe; };
    n.condCtx = this;
    n.clockMs = clockMs;
    n.event = onEvent;
    CHECK(upd.begin(n));
  }
  ysync::LinkInput link() {
    ysync::LinkInput in;
    in.staConnected = true;
    in.rssi = -60;
    in.internet = true;
    in.timeTrust = 2;
    in.utc = 1790000000;
    in.uptimeS = (uint32_t)(g_ms / 1000);
    return in;
  }
  // Heartbeats until one is accepted (registration first), as t_sync does.
  void heartbeat() {
    size_t before = srv.hbBodies.size();
    for (int i = 0; i < 200 && srv.hbBodies.size() == before; ++i) {
      g_ms += 1000;
      cli.tick(g_ms, link());
    }
    if (srv.hbBodies.size() == before) {  // periodic heartbeat not due: ask for one, like "Check now"
      cli.requestHeartbeat();
      g_ms += 1000;
      cli.tick(g_ms, link());
    }
    CHECK(srv.hbBodies.size() > before);
  }
  Result tick() { return upd.tick(g_ms); }
  NetStatus st() { return upd.status(g_ms); }
};

}  // namespace

// ---------- parsing ----------

TEST(net_offer_parsing) {
  Offer o;
  CHECK(!parseOffer("{\"server_time_utc\":1}", o));
  CHECK(!o.present);
  CHECK(!parseOffer("{\"update\":null}", o));
  CHECK(parseOffer("{\"server_time_utc\":1,\"update\":{\"available\":false},\"linked\":true}", o));
  CHECK(o.present && !o.available);
  std::string sha(64, 'a');
  CHECK(parseOffer("{\"update\": {\"available\":true,\"allowed\":true,\"version\":\"3.5.1\",\"size\":1387952,"
                   "\"sha256\":\"" + sha + "\",\"url\":\"/api/v1/device/firmware/3.5.1\"}}", o));
  CHECK(o.available && o.allowed && o.hasSha);
  CHECK(!strcmp(o.version, "3.5.1"));
  CHECK_EQ(o.size, 1387952u);
  CHECK_EQ(o.sha256[0], 0xAA);
  CHECK(!strcmp(o.url, "/api/v1/device/firmware/3.5.1"));
  // Incomplete offers are not installable.
  CHECK(parseOffer("{\"update\":{\"available\":true,\"allowed\":true,\"version\":\"3.5.1\",\"size\":10,"
                   "\"url\":\"/x\"}}", o));
  CHECK(o.present && !o.available);
  char p[100];
  CHECK(offerPath("/api/v1/device/firmware/3.5.1", kBase, p, sizeof(p)));
  CHECK(offerPath("https://boat.example.com/api/v1/device/firmware/3.5.1", kBase, p, sizeof(p)));
  CHECK(!strcmp(p, "/api/v1/device/firmware/3.5.1"));
  CHECK(!offerPath("https://evil.example.com/api/v1/device/firmware/3.5.1", kBase, p, sizeof(p)));
  CHECK(!offerPath("http://boat.example.com/fw", kBase, p, sizeof(p)));
  CHECK(!offerPath("/api/../secret", kBase, p, sizeof(p)));
  CHECK(!offerPath("api/v1/x", kBase, p, sizeof(p)));
}

// ---------- offers ----------

TEST(net_no_update_nothing_downloaded) {
  Rig r;
  r.srv.available = false;
  r.heartbeat();
  CHECK(r.tick() == Result::None);
  CHECK(r.st().wait == Wait::NoUpdate);
  CHECK(r.srv.getPaths.empty());
  CHECK(r.srv.hbBodies.back().find("\"ota\":{\"state\":\"idle\",\"version\":\"3.5.0\",\"reason\":0}") !=
        std::string::npos);
  r.srv.hasUpdate = false;  // older server: no "update" object at all
  r.heartbeat();
  CHECK(r.tick() == Result::None);
  CHECK(r.st().wait == Wait::NoAnswer);
  CHECK(r.srv.getPaths.empty());
}

TEST(net_available_but_not_allowed) {
  Rig r;
  r.srv.allowed = false;
  r.heartbeat();
  for (int i = 0; i < 5; ++i) CHECK(r.tick() == Result::None);
  CHECK(r.st().wait == Wait::NotAllowed);
  CHECK(r.srv.getPaths.empty());
  CHECK(!r.flash.begun);
}

TEST(net_each_condition_blocks_then_all_met_installs) {
  struct Case {
    void (*spoil)(SafeInput&);
    uint32_t bit;
  } cases[] = {
      {[](SafeInput& s) { s.staConnected = false; }, U_STATION},
      {[](SafeInput& s) { s.staUpMs = 4 * 60 * 1000; }, U_STATION_STABLE},
      {[](SafeInput& s) { s.rssi = -76; }, U_RSSI},
      {[](SafeInput& s) { s.timeTrust = 0; }, U_TIME},
      {[](SafeInput& s) { s.pumpRunning = true; }, U_PUMP},
      {[](SafeInput& s) { s.pumpIdleMs = 119 * 1000; }, U_PUMP_RECENT},
      {[](SafeInput& s) { s.wet = true; }, U_WATER},
      {[](SafeInput& s) { s.uptimeMs = 9 * 60 * 1000; }, U_UPTIME},
      {[](SafeInput& s) { s.logWriting = true; }, U_LOG},
      {[](SafeInput& s) { s.manualUpload = true; }, U_MANUAL},
  };
  Rig r;
  r.heartbeat();
  SafeInput good = r.safe;
  for (const Case& c : cases) {
    r.safe = good;
    c.spoil(r.safe);
    CHECK(r.tick() == Result::Waiting);
    NetStatus s = r.st();
    CHECK(s.wait == Wait::Unsafe);
    CHECK((s.unsafe & c.bit) != 0);
    CHECK(r.srv.getPaths.empty());
    CHECK(!unsafeText(s.unsafe).empty());
  }
  // Boundaries that are fine: exactly 5 min of station, -75 dBm, 2 min after the pump, 10 min since start,
  // manual time (trust 1).
  r.safe = good;
  r.safe.staUpMs = 5 * 60 * 1000;
  r.safe.rssi = -75;
  r.safe.pumpIdleMs = 2 * 60 * 1000;
  r.safe.uptimeMs = 10 * 60 * 1000;
  r.safe.timeTrust = 1;
  CHECK(r.tick() == Result::Installed);
  CHECK(r.flash.ended);
  CHECK(r.flash.data.size() == r.srv.file.imageSize);
  CHECK(r.st().state == State::Applied);
  CHECK(!strcmp(r.st().stateVersion, "3.5.1"));
  CHECK_EQ(countEvents(ylog::EV_OTA_STARTED), 1u);
  CHECK_EQ(countEvents(ylog::EV_OTA_APPLIED), 1u);
  CHECK(r.srv.getIds.back() == "YM-a1b2c3d4e5f6");  // device headers on the download
  CHECK_EQ(r.srv.getKeys.back().size(), 64u);
  CHECK(r.upd.otaJson() == "{\"state\":\"applied\",\"version\":\"3.5.1\",\"reason\":0}");
}

TEST(net_offer_size_may_be_the_image_size) {
  Rig r;
  r.srv.sizeOverride = r.srv.file.imageSize;
  r.srv.shaOverride = hex(r.srv.file.imageSha, 32);
  r.heartbeat();
  CHECK(r.tick() == Result::Installed);
}

// ---------- download problems ----------

TEST(net_broken_download_continues_with_range) {
  Rig r;
  r.srv.breakAfter = 1500;
  r.heartbeat();
  CHECK(r.tick() == Result::Installed);
  CHECK_EQ(r.srv.ranges.size(), 2u);
  CHECK_EQ(r.srv.ranges[0], 0u);
  CHECK_EQ(r.srv.ranges[1], 1500u);  // Range: bytes=1500-
  CHECK(r.flash.ended);
  CHECK_EQ(r.flash.begins, 1);
}

TEST(net_download_that_keeps_breaking_fails_and_retries_after_an_hour) {
  Rig r;
  r.srv.breakAlways = 1000;
  r.heartbeat();
  CHECK(r.tick() == Result::Failed);
  CHECK_EQ(r.srv.ranges.size(), 1u + kResumes);
  NetStatus s = r.st();
  CHECK(s.state == State::Failed);
  CHECK_EQ(s.reason, FAIL_BROKEN);
  CHECK_EQ(s.fails, 1);
  CHECK(s.wait == Wait::RetryLater);
  CHECK(r.flash.aborted);
  CHECK(!r.flash.ended);
  CHECK(r.upd.otaJson() == "{\"state\":\"failed\",\"version\":\"3.5.1\",\"reason\":22}");
  size_t gets = r.srv.getPaths.size();
  g_ms += 59 * 60 * 1000;
  CHECK(r.tick() == Result::Waiting);
  CHECK(r.st().wait == Wait::RetryLater);
  CHECK_EQ(r.srv.getPaths.size(), gets);
  r.srv.breakAlways = -1;
  g_ms += 2 * 60 * 1000;
  CHECK(r.tick() == Result::Installed);
}

TEST(net_no_connection_and_403_are_failures) {
  Rig r;
  r.heartbeat();
  r.srv.noConnect = true;
  CHECK(r.tick() == Result::Failed);
  CHECK_EQ(r.st().reason, FAIL_CONNECT);
  r.srv.noConnect = false;
  r.srv.getAllowed = false;
  g_ms += kRetryMs;
  CHECK(r.tick() == Result::Failed);
  CHECK(r.st().state == State::Failed);
  CHECK_EQ(r.st().reason, FAIL_HTTP);
  CHECK_EQ(r.st().fails, 2);
}

TEST(net_bad_signature_is_rejected_before_writing) {
  Rig r;
  r.srv.file = makeFile("3.5.1", true);
  r.heartbeat();
  CHECK(r.tick() == Result::Failed);
  NetStatus s = r.st();
  CHECK(s.state == State::Rejected);
  CHECK_EQ(s.reason, REJ_SIGNATURE);
  CHECK_EQ(r.flash.begins, 0);  // nothing written
  CHECK_EQ(countEvents(ylog::EV_OTA_REJECTED), 1u);
  CHECK(g_events.back().second == REJ_SIGNATURE);
  CHECK(r.upd.otaJson() == "{\"state\":\"rejected\",\"version\":\"3.5.1\",\"reason\":4}");
}

TEST(net_same_or_lower_version_is_not_installed) {
  Rig r;
  r.srv.offerVersion = "3.5.0";  // same as running
  r.srv.file = makeFile("3.5.0");
  r.heartbeat();
  CHECK(r.tick() == Result::None);
  CHECK(r.st().wait == Wait::NotNewer);
  r.srv.offerVersion = "3.4.1";  // lower
  r.srv.file = makeFile("3.4.1");
  r.heartbeat();
  CHECK(r.tick() == Result::None);
  CHECK(r.st().wait == Wait::NotNewer);
  CHECK(r.srv.getPaths.empty());
  // Announced as newer, but the signed file is the running or a lower version.
  r.srv.offerVersion = "3.5.1";
  r.srv.file = makeFile("3.4.1");
  r.heartbeat();
  CHECK(r.tick() == Result::Failed);
  CHECK(r.st().state == State::Rejected);
  CHECK_EQ(r.st().reason, REJ_VERSION);
  CHECK_EQ(r.flash.begins, 0);
  // Announced 3.5.1, signed as 3.5.2: not what the owner allowed.
  r.srv.file = makeFile("3.5.2");
  g_ms += kRetryMs;
  CHECK(r.tick() == Result::Failed);
  CHECK_EQ(r.st().reason, REJ_OFFER);
  CHECK(!r.flash.ended);
}

TEST(net_bad_sha256_is_rejected) {
  Rig r;
  r.srv.file = makeFile("3.5.1", false, true);  // image differs from its signed SHA-256
  r.heartbeat();
  CHECK(r.tick() == Result::Failed);
  CHECK(r.st().state == State::Rejected);
  CHECK_EQ(r.st().reason, REJ_HASH);
  CHECK(!r.flash.ended);
  CHECK(r.flash.aborted);
  // Good file, but the server announced another SHA-256: corrupted on the way.
  r.srv.file = makeFile("3.5.1");
  r.srv.shaOverride = std::string(64, '0');
  r.heartbeat();
  g_ms += kRetryMs;
  CHECK(r.tick() == Result::Failed);
  CHECK_EQ(r.st().reason, REJ_OFFER);
  CHECK(!r.flash.ended);
  // And another size.
  r.srv.shaOverride.clear();
  r.srv.sizeOverride = 100;
  r.heartbeat();
  g_ms += kRetryMs;
  CHECK(r.tick() == Result::Failed);
  CHECK_EQ(r.st().reason, REJ_OFFER);
}

TEST(net_three_failures_then_only_a_newer_version) {
  Rig r;
  r.srv.file = makeFile("3.5.1", true);
  r.heartbeat();
  for (int i = 0; i < 3; ++i) {
    CHECK(r.tick() == Result::Failed);
    g_ms += kRetryMs;
  }
  CHECK(r.st().wait == Wait::Bad);  // marked bad after the third failure (D96)
  CHECK(r.upd.isBad("3.5.1"));
  size_t gets = r.srv.getPaths.size();
  for (int i = 0; i < 3; ++i) {
    g_ms += kRetryMs;
    CHECK(r.tick() == Result::None);
  }
  CHECK_EQ(r.srv.getPaths.size(), gets);
  // The count survives a restart.
  r.upd = NetUpdate();
  r.startUpd();
  r.heartbeat();
  CHECK(r.tick() == Result::None);
  CHECK(r.st().wait == Wait::Bad);
  // A newer version is tried at once.
  r.srv.offerVersion = "3.5.2";
  r.srv.file = makeFile("3.5.2");
  r.heartbeat();
  CHECK(r.tick() == Result::Installed);
}

TEST(net_condition_lost_during_download_pauses_without_counting) {
  Rig r;
  r.heartbeat();
  r.srv.onChunk = [](uint32_t delivered) {
    if (delivered > 3000) g_rig->safe.pumpRunning = true;
  };
  CHECK(r.tick() == Result::Paused);
  NetStatus s = r.st();
  CHECK(s.wait == Wait::Paused);
  CHECK((s.unsafe & U_PUMP) != 0);
  CHECK_EQ(s.fails, 0);
  CHECK(s.state == State::Idle);  // nothing reported as failed
  CHECK(r.flash.aborted);
  CHECK(!r.flash.ended);
  r.srv.onChunk = nullptr;
  r.safe.pumpRunning = false;
  g_ms += 5 * 60 * 1000;
  CHECK(r.tick() == Result::Waiting);  // pause of 10 min
  CHECK(r.st().wait == Wait::Paused);
  g_ms += 6 * 60 * 1000;
  r.safe.pumpIdleMs = 0;  // the pump just stopped: 2 more minutes
  CHECK(r.tick() == Result::Waiting);
  CHECK((r.st().unsafe & U_PUMP_RECENT) != 0);
  r.safe.pumpIdleMs = 3 * 60 * 1000;
  CHECK(r.tick() == Result::Installed);
  CHECK_EQ(r.srv.ranges.back(), 0u);  // a fresh download from the start
}

TEST(net_url_on_another_host_is_refused) {
  Rig r;
  r.srv.url = "https://evil.example.com/api/v1/device/firmware/3.5.1";
  r.heartbeat();
  CHECK(r.tick() == Result::Failed);
  CHECK_EQ(r.st().reason, FAIL_URL);
  CHECK(r.srv.getPaths.empty());
}

// ---------- after the restart ----------

TEST(net_confirm_rules) {
  int32_t why = 0;
  {  // page upload: self-test with network within 120 s
    Confirmer c(false);
    ConfirmInput in;
    in.uptimeMs = 15000;
    CHECK(c.step(in, why) == Verdict::Wait);
    in.selfTestOk = true;
    CHECK(c.step(in, why) == Verdict::Confirm);
  }
  {  // self-test never passes: rollback at 120 s, both kinds
    Confirmer c(true);
    ConfirmInput in;
    in.uptimeMs = 119000;
    CHECK(c.step(in, why) == Verdict::Wait);
    in.uptimeMs = 120000;
    CHECK(c.step(in, why) == Verdict::Rollback);
    CHECK_EQ(why, RB_SELF_TEST);
  }
  {  // from the server: station up, heartbeat accepted within 10 min
    Confirmer c(true);
    ConfirmInput in;
    in.selfTestOk = true;
    in.staConnected = in.syncOn = true;
    in.uptimeMs = 20000;
    CHECK(c.step(in, why) == Verdict::Wait);
    in.uptimeMs = 400000;
    in.heartbeatsOk = 1;
    CHECK(c.step(in, why) == Verdict::Confirm);
  }
  {  // station up, no heartbeat in 10 min: rollback
    Confirmer c(true);
    ConfirmInput in;
    in.selfTestOk = true;
    in.staConnected = in.syncOn = true;
    in.uptimeMs = 20000;
    CHECK(c.step(in, why) == Verdict::Wait);
    in.uptimeMs = 599000;
    CHECK(c.step(in, why) == Verdict::Wait);
    in.uptimeMs = 600000;
    CHECK(c.step(in, why) == Verdict::Rollback);
    CHECK_EQ(why, RB_NO_HEARTBEAT);
  }
  {  // no station for 10 min: the self-test is enough
    Confirmer c(true);
    ConfirmInput in;
    in.selfTestOk = true;
    in.uptimeMs = 20000;
    CHECK(c.step(in, why) == Verdict::Wait);
    in.selfTestOk = false;  // AP only later: passed once is enough
    in.uptimeMs = 600000;
    CHECK(c.step(in, why) == Verdict::Confirm);
  }
}

TEST(net_rollback_without_heartbeat_marks_the_version_bad) {
  Rig r;
  r.heartbeat();
  CHECK(r.tick() == Result::Installed);
  // "Restart" into 3.5.1.
  Rig n;
  n.kv = r.kv;
  n.running = "3.5.1";
  n.upd = NetUpdate();
  n.startUpd();
  CHECK(n.upd.pendingFromServer());
  CHECK(n.upd.otaJson() == "{\"state\":\"applied\",\"version\":\"3.5.1\",\"reason\":0}");
  Confirmer c(true);
  ConfirmInput in;
  in.selfTestOk = in.staConnected = in.syncOn = true;
  int32_t why = 0;
  in.uptimeMs = 30000;
  CHECK(c.step(in, why) == Verdict::Wait);
  in.uptimeMs = 600000;
  CHECK(c.step(in, why) == Verdict::Rollback);
  n.upd.rollingBack(why);
  CHECK(n.upd.isBad("3.5.1"));
  // The bootloader starts 3.5.0 again: the same offer is not installed automatically.
  Rig o;
  o.kv = n.kv;
  o.upd = NetUpdate();
  o.startUpd();
  CHECK(!o.upd.pendingFromServer());
  CHECK(o.upd.otaJson() == "{\"state\":\"rolled_back\",\"version\":\"3.5.1\",\"reason\":2}");
  o.heartbeat();
  CHECK(o.srv.hbBodies.back().find("\"ota\":{\"state\":\"rolled_back\",\"version\":\"3.5.1\",\"reason\":2}") !=
        std::string::npos);
  CHECK(o.cli.lastHeartbeatBody() == o.srv.hbBodies.back());
  CHECK(o.tick() == Result::None);
  CHECK(o.st().wait == Wait::Bad);
  CHECK(o.srv.getPaths.empty());
  // The status stays in every heartbeat, also after another restart (kept in NVS, no server acknowledgement).
  o.heartbeat();
  CHECK(o.srv.hbBodies.back().find("\"ota\":{\"state\":\"rolled_back\",\"version\":\"3.5.1\",\"reason\":2}") !=
        std::string::npos);
  {
    Rig p;
    p.kv = o.kv;
    p.upd = NetUpdate();
    p.startUpd();
    p.heartbeat();
    CHECK(p.srv.hbBodies.back().find("\"ota\":{\"state\":\"rolled_back\",\"version\":\"3.5.1\",\"reason\":2}") !=
          std::string::npos);
  }
  g_rig = &o;  // p is gone
  // A newer one is.
  o.srv.offerVersion = "3.5.2";
  o.srv.file = makeFile("3.5.2");
  o.heartbeat();
  CHECK(o.tick() == Result::Installed);
}

TEST(net_new_firmware_that_never_confirms_is_marked_bad_by_the_old_one) {
  Rig r;
  r.heartbeat();
  CHECK(r.tick() == Result::Installed);
  // 3.5.1 crashed before confirming; the bootloader went back to 3.5.0, which starts with net_ver = 3.5.1.
  Rig o;
  o.kv = r.kv;
  o.upd = NetUpdate();
  o.startUpd();
  CHECK(o.upd.isBad("3.5.1"));
  CHECK(o.upd.otaJson() == "{\"state\":\"rolled_back\",\"version\":\"3.5.1\",\"reason\":3}");
}

TEST(net_confirmed_after_heartbeat_reports_confirmed) {
  Rig r;
  r.heartbeat();
  CHECK(r.tick() == Result::Installed);
  Rig n;
  n.kv = r.kv;
  n.running = "3.5.1";
  n.upd = NetUpdate();
  n.startUpd();
  n.srv.available = false;
  n.heartbeat();  // carries "applied"
  CHECK(n.srv.hbBodies.back().find("\"state\":\"applied\"") != std::string::npos);
  CHECK(n.cli.heartbeatsOk() >= 1);
  n.upd.confirmed();
  n.heartbeat();
  CHECK(n.srv.hbBodies.back().find("\"ota\":{\"state\":\"confirmed\",\"version\":\"3.5.1\",\"reason\":0}") !=
        std::string::npos);
  CHECK(!n.upd.pendingFromServer());
}

TEST(net_bad_list_keeps_the_last_four) {
  Rig r;
  const char* v[] = {"3.5.1", "3.5.2", "3.5.3", "3.5.4", "3.5.5"};
  for (const char* x : v) {
    Rig n;
    n.kv = r.kv;
    n.running = x;
    n.upd = NetUpdate();
    n.startUpd();
    n.upd.rollingBack(RB_SELF_TEST);
    r.kv = n.kv;
  }
  r.upd = NetUpdate();
  r.startUpd();
  CHECK(!r.upd.isBad("3.5.1"));  // oldest forgotten
  for (int i = 1; i < 5; ++i) CHECK(r.upd.isBad(v[i]));
  CHECK(!r.upd.isBad("3.5"));  // whole versions only
  CHECK(!r.upd.isBad("3.5.10"));
  CHECK(!strcmp(r.st().bad, "3.5.2,3.5.3,3.5.4,3.5.5"));
}

TEST(net_check_now_sends_a_heartbeat_at_once) {
  Rig r;
  r.heartbeat();
  size_t n = r.srv.hbBodies.size();
  g_ms += 1000;
  CHECK(r.cli.tick(g_ms, r.link()) == ysync::Op::None);  // next periodic heartbeat in 5 min
  r.cli.requestHeartbeat();
  g_ms += 1000;
  CHECK(r.cli.tick(g_ms, r.link()) == ysync::Op::Heartbeat);
  CHECK_EQ(r.srv.hbBodies.size(), n + 1);
}

TEST(net_stream_page_upload_pipeline) {
  // The page upload uses the same stream: whole file in odd pieces.
  File f = makeFile("3.5.1");
  FakeFlash flash;
  Sha256Ref h;
  OtaStream s;
  StreamConfig c;
  c.running = kRunning;
  c.partitionSize = 0x300000;
  c.verify = fakeVerify;
  c.imageOk = imageOk;
  c.flash = &flash;
  c.hash = &h;
  s.start(c);
  size_t pos = 0, step = 7;
  while (pos < f.bytes.size()) {
    size_t n = f.bytes.size() - pos < step ? f.bytes.size() - pos : step;
    CHECK_EQ(s.feed(&f.bytes[pos], n), REJ_NONE);
    pos += n;
    step = step * 3 % 1000 + 1;
  }
  CHECK_EQ(s.finish(), REJ_NONE);
  CHECK(flash.ended);
  // Ends early.
  s.start(c);
  s.feed(f.bytes.data(), 3000);
  CHECK_EQ(s.finish(), REJ_INCOMPLETE);
  CHECK(flash.aborted);
  // Only a part of the manifest.
  s.start(c);
  s.feed(f.bytes.data(), 100);
  CHECK_EQ(s.finish(), REJ_FORMAT);
}

// ---------- restart during the download (D96) ----------

namespace {
struct Crash {};  // stands for a watchdog reset or a power cut in the middle of the download
void crashAfter3000(uint32_t delivered) {
  if (delivered > 3000) throw Crash();
}
// Runs one tick that "restarts" the central mid-download, then starts a fresh NetUpdate on the same NVS.
void crashOnce(Rig& r) {
  r.srv.onChunk = crashAfter3000;
  bool crashed = false;
  try {
    r.tick();
  } catch (const Crash&) {
    crashed = true;
  }
  CHECK(crashed);
  r.srv.onChunk = nullptr;
  r.upd = NetUpdate();  // restart: RAM state lost, NVS kept
  r.startUpd();
}
}  // namespace

TEST(net_restart_during_download_counts_as_failure) {
  Rig r;
  r.heartbeat();
  crashOnce(r);
  NetStatus s = r.st();
  CHECK(s.state == State::Failed);
  CHECK_EQ(s.reason, FAIL_REBOOT);
  CHECK(!strcmp(s.stateVersion, "3.5.1"));
  CHECK(r.upd.otaJson() == "{\"state\":\"failed\",\"version\":\"3.5.1\",\"reason\":24}");
  // Counted once: another restart without a download adds nothing.
  r.upd = NetUpdate();
  r.startUpd();
  r.heartbeat();
  CHECK_EQ(r.st().fails, 1);
  // Not more than once an hour, counted from the start.
  CHECK(r.tick() == Result::Waiting);
  CHECK(r.st().wait == Wait::RetryLater);
}

TEST(net_three_restarts_during_download_mark_the_version_bad) {
  Rig r;
  r.heartbeat();
  for (int i = 0; i < 3; ++i) {
    g_ms += kRetryMs;  // an hour since the start of this run
    r.heartbeat();
    crashOnce(r);
  }
  CHECK(r.upd.isBad("3.5.1"));
  r.heartbeat();
  g_ms += 5 * kRetryMs;
  size_t gets = r.srv.getPaths.size();
  CHECK(r.tick() == Result::None);
  CHECK(r.st().wait == Wait::Bad);
  CHECK_EQ(r.srv.getPaths.size(), gets);  // no fourth download
  CHECK(!strcmp(r.st().bad, "3.5.1"));
  // A newer version is downloaded and installed.
  r.srv.offerVersion = "3.5.2";
  r.srv.file = makeFile("3.5.2");
  r.heartbeat();
  CHECK(r.tick() == Result::Installed);
}

TEST(net_normal_outcomes_leave_no_attempt_behind) {
  Rig r;
  r.heartbeat();
  r.srv.breakAlways = 1000;  // failure counted in this run
  CHECK(r.tick() == Result::Failed);
  r.upd = NetUpdate();
  r.startUpd();
  CHECK_EQ(r.st().reason, FAIL_BROKEN);  // not turned into a second, restart failure
  r.heartbeat();
  CHECK_EQ(r.st().fails, 1);
  // Paused by a lost condition: not a failure, and a restart afterwards is not one either.
  Rig p;
  p.heartbeat();
  p.srv.onChunk = [](uint32_t delivered) {
    if (delivered > 3000) g_rig->safe.wet = true;
  };
  CHECK(p.tick() == Result::Paused);
  p.srv.onChunk = nullptr;
  p.upd = NetUpdate();
  p.startUpd();
  p.heartbeat();
  CHECK(p.st().state == State::Idle);
  CHECK_EQ(p.st().fails, 0);
}

TEST(net_installed_version_is_not_a_restart_failure_and_confirm_clears_the_attempt) {
  Rig r;
  r.heartbeat();
  CHECK(r.tick() == Result::Installed);
  Rig n;  // restart into 3.5.1: the attempt counter names the running version
  n.kv = r.kv;
  n.running = "3.5.1";
  n.upd = NetUpdate();
  n.startUpd();
  CHECK(n.upd.pendingFromServer());
  CHECK(n.upd.otaJson() == "{\"state\":\"applied\",\"version\":\"3.5.1\",\"reason\":0}");
  n.upd.confirmed();
  // Restarting 3.5.1 again: nothing pending, nothing counted.
  n.upd = NetUpdate();
  n.startUpd();
  CHECK(!n.upd.pendingFromServer());
  CHECK(n.upd.otaJson() == "{\"state\":\"confirmed\",\"version\":\"3.5.1\",\"reason\":0}");
  // New firmware crashed before confirming: the old one counts it as rolled back, not also as a restart failure.
  Rig a;
  a.heartbeat();
  CHECK(a.tick() == Result::Installed);
  Rig o;
  o.kv = a.kv;
  o.upd = NetUpdate();
  o.startUpd();
  CHECK(o.upd.otaJson() == "{\"state\":\"rolled_back\",\"version\":\"3.5.1\",\"reason\":3}");
  o.heartbeat();
  CHECK_EQ(o.st().fails, 0);
}

// ---------- heartbeat "ota" report until acknowledged (D98) ----------

namespace {
bool hasOta(const std::string& body) { return body.find("\"ota\":") != std::string::npos; }
const char* kRolledBack = "\"ota\":{\"state\":\"rolled_back\",\"version\":\"3.5.1\",\"reason\":1}";
// 3.5.1 failed its self-test; the old firmware 3.5.0 starts again.
void rolledBack(Rig& o) {
  Rig n;
  n.running = "3.5.1";
  n.upd = NetUpdate();
  n.startUpd();
  n.upd.rollingBack(RB_SELF_TEST);
  o.kv = n.kv;
  o.upd = NetUpdate();
  o.startUpd();
  g_rig = &o;
  o.srv.available = false;
}
}  // namespace

TEST(net_report_without_ack_needs_three_heartbeats_and_24_hours) {
  Rig o;
  rolledBack(o);
  for (int i = 0; i < 5; ++i) {  // more than 3 within an hour: still open
    o.heartbeat();
    CHECK(o.srv.hbBodies.back().find(kRolledBack) != std::string::npos);
    o.srv.now += 600;
  }
  CHECK(o.st().reportOpen);
  CHECK_EQ(o.st().reportSent, 5);
  o.srv.now += 24 * 3600;  // 24 h after the first accepted one: this heartbeat still carries it, then it stops
  o.heartbeat();
  CHECK(o.srv.hbBodies.back().find(kRolledBack) != std::string::npos);
  CHECK(!o.st().reportOpen && !o.st().reportAcked);
  o.heartbeat();
  CHECK(!hasOta(o.srv.hbBodies.back()));
}

TEST(net_report_24_hours_alone_is_not_enough) {
  Rig o;
  rolledBack(o);
  o.heartbeat();
  o.srv.now += 30 * 3600;  // the device was offline for a day: still 3 accepted heartbeats
  o.heartbeat();
  CHECK(o.st().reportOpen);
  o.heartbeat();
  CHECK(o.srv.hbBodies.back().find(kRolledBack) != std::string::npos);
  CHECK(!o.st().reportOpen);
  o.heartbeat();
  CHECK(!hasOta(o.srv.hbBodies.back()));
}

TEST(net_report_closed_by_ota_ack_of_its_version_only) {
  Rig o;
  rolledBack(o);
  o.srv.otaAck = "3.5.0";  // another version: not an acknowledgement
  o.heartbeat();
  o.heartbeat();
  CHECK(o.st().reportOpen);
  CHECK(o.srv.hbBodies.back().find(kRolledBack) != std::string::npos);
  o.srv.otaAck = "3.5.1";
  o.heartbeat();
  CHECK(o.srv.hbBodies.back().find(kRolledBack) != std::string::npos);
  CHECK(!o.st().reportOpen && o.st().reportAcked);
  o.heartbeat();
  CHECK(!hasOta(o.srv.hbBodies.back()));
}

TEST(net_report_survives_restarts) {
  Rig o;
  rolledBack(o);
  o.heartbeat();
  o.heartbeat();
  {  // restart: the count and the time go on
    Rig p;
    p.kv = o.kv;
    p.upd = NetUpdate();
    p.startUpd();
    p.srv.available = false;
    p.srv.now = o.srv.now + 25 * 3600;
    CHECK(p.st().reportOpen);
    CHECK_EQ(p.st().reportSent, 2);
    p.heartbeat();
    CHECK(p.srv.hbBodies.back().find(kRolledBack) != std::string::npos);
    CHECK(!p.st().reportOpen);
    o.kv = p.kv;
  }
  o.upd = NetUpdate();
  o.startUpd();
  g_rig = &o;
  o.heartbeat();  // closed stays closed after a restart
  CHECK(!hasOta(o.srv.hbBodies.back()));
  CHECK(o.upd.otaJson().find("rolled_back") != std::string::npos);  // the page still shows it
}

TEST(net_report_reopens_when_older_firmware_wrote_the_state) {
  Rig o;
  rolledBack(o);
  o.srv.otaAck = "3.5.1";
  o.heartbeat();
  CHECK(!o.st().reportOpen);
  o.kv.erase("ym-ota", "rep_for");  // as if a firmware before 3.5.5 had written a state
  o.upd = NetUpdate();
  o.startUpd();
  g_rig = &o;
  CHECK(o.st().reportOpen);
  CHECK_EQ(o.st().reportSent, 0);
}

TEST(net_report_new_update_replaces_it_and_ack_of_applied_does_not_close_confirmed) {
  Rig r;
  r.srv.echoAck = true;  // future server
  r.heartbeat();
  CHECK(r.srv.hbBodies.back().find("\"state\":\"idle\"") != std::string::npos);
  r.heartbeat();
  CHECK(!hasOta(r.srv.hbBodies.back()));  // idle acknowledged
  CHECK(r.tick() == Result::Installed);   // a new update: new report "applied"
  Rig n;
  n.kv = r.kv;
  n.running = "3.5.1";
  n.upd = NetUpdate();
  n.startUpd();
  n.srv.available = false;
  n.srv.echoAck = true;
  n.heartbeat();
  CHECK(n.srv.hbBodies.back().find("\"ota\":{\"state\":\"applied\",\"version\":\"3.5.1\"") != std::string::npos);
  CHECK(!n.st().reportOpen);
  n.upd.confirmed();  // same version, new state: reported again until acknowledged
  CHECK(n.st().reportOpen);
  n.heartbeat();
  CHECK(n.srv.hbBodies.back().find("\"ota\":{\"state\":\"confirmed\",\"version\":\"3.5.1\",\"reason\":0}") !=
        std::string::npos);
  CHECK(n.st().reportAcked);
  n.heartbeat();
  CHECK(!hasOta(n.srv.hbBodies.back()));
}

TEST(net_report_ack_for_an_older_heartbeat_does_not_close_a_newer_state) {
  Rig o;
  rolledBack(o);
  o.srv.otaAck = "3.5.1";
  // The state changes between building the heartbeat and reading its answer (on the device: the confirmation
  // runs in loopTask). The ack names the new state's version (3.5.0) but belongs to the older report.
  std::string body = o.upd.heartbeatOta();
  CHECK(!body.empty());
  o.upd.rollingBack(RB_NO_HEARTBEAT);  // new state for the same version
  o.upd.onHeartbeatAnswer("{\"server_time_utc\":1790000000,\"ota_ack\":\"3.5.0\"}");
  CHECK(o.st().reportOpen);
  CHECK_EQ(o.st().reportSent, 0);
}

TEST(rollback_note_tells_power_loss_from_crash_and_self_test_d110) {
  using yota::RunEnd;
  auto note = [](int32_t r, RunEnd e, bool checked, uint32_t m, const char* why) {
    return yota::rollbackNote(r, e, checked, m, why);
  };
  // The bootloader went back (code 3 for the server): the reset reason tells why the run ended.
  CHECK(note(yota::RB_DID_NOT_START, RunEnd::PowerLost, true, 0, "") == "power was lost before confirmation");
  CHECK(note(yota::RB_DID_NOT_START, RunEnd::PowerLost, true, yota::PB_HEARTBEAT, "") ==
        "power was lost before confirmation; still waiting for: first heartbeat accepted by the server");
  CHECK(note(yota::RB_DID_NOT_START, RunEnd::Crash, false, 0, "") ==
        "new firmware crashed before confirmation; stopped before its first self-test (10 s)");
  CHECK(note(yota::RB_DID_NOT_START, RunEnd::Watchdog, true, 0, "") == "watchdog restart before confirmation");
  CHECK(note(yota::RB_DID_NOT_START, RunEnd::Brownout, true, 0, "") ==
        "supply voltage dropped (brownout) before confirmation");
  CHECK(note(yota::RB_DID_NOT_START, RunEnd::Restart, true, 0, "factory reset") ==
        "restarted before confirmation (factory reset)");
  CHECK(note(yota::RB_DID_NOT_START, RunEnd::Restart, true, 0, "") == "restarted before confirmation");
  CHECK(note(yota::RB_DID_NOT_START, RunEnd::Unknown, true, 0, "") == "new firmware did not start");
  // The firmware decided itself (codes 1 and 2): the condition that was missing.
  CHECK(note(yota::RB_SELF_TEST, RunEnd::Unknown, true, yota::PB_NETWORK | yota::PB_HEARTBEAT, "") ==
        "self-test failed: Wi-Fi (station or access point)");
  CHECK(note(yota::RB_SELF_TEST, RunEnd::Unknown, true, yota::PB_LOG | yota::PB_TASKS, "") ==
        "self-test failed: log writes, all tasks running");
  CHECK(note(yota::RB_SELF_TEST, RunEnd::Unknown, true, 0, "") == "self-test failed: not passed within 120 s");
  CHECK(note(yota::RB_NO_HEARTBEAT, RunEnd::Unknown, true, yota::PB_HEARTBEAT, "") ==
        "no heartbeat accepted by the server within 10 min");
  CHECK(note(0, RunEnd::PowerLost, true, 0, "") == "");
  CHECK(yota::pendingText(0) == "");
  CHECK(yota::pendingText(yota::PB_NVS | yota::PB_FORCED | (1u << 12)) ==
        "settings storage (NVS), forced failure (test build), other (0x1000)");
}
