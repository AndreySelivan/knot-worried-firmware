// Server sync (core/sync_client) against a fake server: registration, batches, retries,
// broken connections, ack handling, claim and unlink.
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/cred_store.h"
#include "core/event_log.h"
#include "core/sync_client.h"
#include "core/sync_watch.h"
#include "mem_kv_store.h"
#include "mem_seg_store.h"
#include "test.h"

using namespace ysync;
using ylog::EventLog;
using ylog::LogEventInput;
using ylog::LogRecord;

namespace {

uint32_t g_seed = 7;
void rnd(uint8_t* b, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    g_seed = g_seed * 1103515245u + 12345u;
    b[i] = (uint8_t)(g_seed >> 16);
  }
}
uint32_t rnd32() {
  uint8_t b[4];
  rnd(b, 4);
  return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

std::vector<std::pair<uint8_t, int32_t>> g_events;
void onEvent(uint8_t t, int32_t v) { g_events.push_back({t, v}); }
size_t countEvents(uint8_t t) {
  size_t n = 0;
  for (auto& e : g_events) n += e.first == t;
  return n;
}

std::vector<uint8_t> unb64(const std::string& s) {
  auto val = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' ? 62 : c == '/' ? 63 : -1;
  };
  std::vector<uint8_t> out;
  uint32_t acc = 0;
  int bits = 0;
  for (char c : s) {
    int v = val(c);
    if (v < 0) continue;
    acc = acc << 6 | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back((uint8_t)(acc >> bits));
    }
  }
  return out;
}

// Server double: follows the server contract v1 (docs/SERVER_API.md).
struct FakeServer : Transport {
  struct Dev {
    std::string key;
    bool linked = false;  // the owner pressed "Connect this yacht"
    std::set<uint32_t> seqs;
    uint32_t epoch = 0;
    int emails = 0;
    std::string pendingEmail;  // link e-mail sent, not confirmed yet
    uint32_t sentAt = 0;
  };
  bool newFields = true;   // heartbeat with linked / claim_pending (contract update)
  bool chans = false;      // knows channels (D108): answers "ch_rev"
  bool chStore = true;     // stores a received "chd"
  bool chV2 = false;       // channels v2 (D111): answers "ch_v":2 next to "ch_rev"
  std::string chRev;       // revision of the stored description
  int mailStatus = 0;      // != 0: claim answers 502 (e-mail not sent) or 503 (e-mail not set up), empty body
  // 403 {"detail":...} (D102): on every request with the key / on claim only; "" = off. Body as given.
  std::string deny403, claim403;
  int claimStatus = 0;     // != 0: claim answers this status with claimBody
  std::string claimBody;
  std::map<std::string, Dev> devs;
  int down = 0;            // != 0: requests fail with this status (-1 = no connection)
  bool loseAnswer = false; // store the batch but the answer never arrives (connection broken)
  std::vector<std::string> paths, bodies, ids, keys;
  size_t batches = 0, maxBatch = 0, duplicates = 0;
  uint32_t now = 1762862400;

  static std::string mask(const std::string& e) {
    char m[80];
    maskEmail(e.c_str(), m, sizeof(m));
    return m;
  }
  static std::string field(const std::string& j, const char* k) {
    std::string v;
    jsonString(j, k, v);
    return v;
  }

  HttpResult post(const char* path, const char* deviceId, const char* key, const std::string& json) override {
    paths.push_back(path);
    bodies.push_back(json);
    ids.push_back(deviceId);
    keys.push_back(key);
    HttpResult r;
    if (down) {
      r.status = down;
      return r;
    }
    if (!strcmp(path, "/api/v1/device/register")) {
      std::string id = field(json, "device_id"), k = field(json, "key");
      if (id.empty() || k.size() != 64 || field(json, "fw").empty()) {
        r.status = 400;
        return r;
      }
      auto it = devs.find(id);
      if (it == devs.end()) {
        devs[id].key = k;
        r.status = 200;
        r.body = "{\"status\":\"registered\"}";
      } else if (it->second.key == k) {
        r.status = 200;
        r.body = "{\"status\":\"known\"}";
      } else if (it->second.linked) {
        r.status = 409;
        r.body = "{\"error\":\"linked\"}";
      } else {
        it->second.key = k;
        r.status = 200;
        r.body = "{\"status\":\"registered\"}";
      }
      return r;
    }
    auto it = devs.find(deviceId);
    if (it == devs.end() || it->second.key != key) {
      r.status = 401;
      return r;
    }
    Dev& d = it->second;
    bool isClaim = !strcmp(path, "/api/v1/device/claim");
    if (!deny403.empty() || (isClaim && !claim403.empty())) {
      r.status = 403;
      r.body = deny403.empty() ? claim403 : deny403;
      return r;
    }
    if (isClaim && claimStatus) {
      r.status = claimStatus;
      r.body = claimBody;
      return r;
    }
    if (!strcmp(path, "/api/v1/device/log")) {
      uint32_t epoch = 0;
      jsonU32(json, "epoch", epoch);
      std::vector<uint8_t> raw = unb64(field(json, "records"));
      size_t count = raw.size() / 32;
      if (raw.empty() || raw.size() % 32 || count > 200) {
        r.status = 400;
        return r;
      }
      if (epoch != d.epoch) {
        d.epoch = epoch;
        d.seqs.clear();
      }
      for (size_t i = 0; i < count; ++i) {
        LogRecord rec;
        if (ylog::unpackRecord(&raw[i * 32], rec) != ylog::Unpack::Ok) {
          r.status = 400;
          return r;
        }
        if (!d.seqs.insert(rec.seq).second) ++duplicates;
      }
      ++batches;
      if (count > maxBatch) maxBatch = count;
      if (loseAnswer) {
        loseAnswer = false;
        r.status = -1;
        return r;
      }
      r.status = 200;
      r.body = "{\"ack_seq\":" + std::to_string(*d.seqs.rbegin()) + "}";
      return r;
    }
    if (!strcmp(path, "/api/v1/device/heartbeat")) {
      uint32_t v;
      if (field(json, "fw").empty() || !jsonU32(json, "uptime_s", v) || json.find("\"rssi\":") == std::string::npos ||
          !jsonU32(json, "log_used_pct", v) || !jsonU32(json, "time_trust", v)) {
        r.status = 400;
        return r;
      }
      r.status = 200;
      r.body = "{\"server_time_utc\":" + std::to_string(now);
      if (newFields) {
        std::string m = mask(d.pendingEmail);
        r.body += std::string(",\"linked\":") + (d.linked ? "true" : "false") + ",\"email_masked\":\"" +
                  (d.linked ? m : "") + "\",\"claim_pending\":" + (!d.linked && !d.pendingEmail.empty() ? "true" : "false") +
                  ",\"claim_email_masked\":\"" + (d.linked ? "" : m) + "\"";
      }
      if (chans) {
        size_t at = json.find("\"chd\":");
        std::string rev;
        if (at != std::string::npos && chStore && jsonString(json.substr(at + 6), "r", rev)) chRev = rev;
        r.body += ",\"ch_rev\":\"" + chRev + "\"";
        if (chV2) r.body += ",\"ch_v\":2";
      }
      r.body += "}";
      return r;
    }
    if (!strcmp(path, "/api/v1/device/claim")) {
      std::string e = field(json, "email");
      bool resend = false;
      jsonBool(json, "resend", resend);
      if (e.empty()) {
        r.status = 400;
        return r;
      }
      if (resend && now < d.sentAt + 600) {
        r.status = 429;
        r.body = "{\"status\":\"limit\"}";  // the board looks at the status code only
        return r;
      }
      if (d.emails >= 3) {
        r.status = 429;
        r.body = "{\"status\":\"limit\"}";
        return r;
      }
      if (mailStatus) {
        r.status = mailStatus;
        return r;
      }
      bool already = !resend && e == d.pendingEmail && now < d.sentAt + 600;
      if (!already) {
        ++d.emails;
        d.sentAt = now;
      }
      d.pendingEmail = e;
      r.status = 200;
      r.body = "{\"status\":\"email_sent\",\"sent_at\":" + std::to_string(d.sentAt) + ",\"email_masked\":\"" + mask(e) +
               "\",\"already_sent\":" + (already ? "true" : "false") + "}";
      return r;
    }
    r.status = 404;
    return r;
  }
  size_t count(const char* p) const {
    size_t n = 0;
    for (auto& s : paths) n += s == p;
    return n;
  }
};

struct EventLogSource : LogSource {
  EventLog& log;
  explicit EventLogSource(EventLog& l) : log(l) {}
  uint32_t epoch() override { return log.epoch(); }
  uint32_t sentSeq() override { return log.stats().sentSeq; }
  uint32_t unsent() override { return log.stats().unsent; }
  uint8_t usedPct() override { return 7; }
  size_t read(uint32_t after, size_t max, uint8_t* out, uint32_t& first, uint32_t& last) override {
    struct C {
      uint8_t* out;
      size_t n, max;
      uint32_t first, last;
    } c{out, 0, max, 0, 0};
    log.forEach(after + 1, [](const LogRecord& r, void* p) {
      C& c = *static_cast<C*>(p);
      ylog::packRecord(r, c.out + c.n * 32);
      if (!c.n) c.first = r.seq;
      c.last = r.seq;
      return ++c.n < c.max;
    }, &c);
    first = c.first;
    last = c.last;
    return c.n;
  }
  bool markSent(uint32_t s) override { return log.markSent(s); }
};

ylog::Stamp stampNow() { return ylog::Stamp{1700000000u, 2, 10}; }

struct Rig {
  MemKvStore kv, secKv;
  MemSegStore seg{64 * 1024 * 40};
  ycred::CredStore creds{secKv};
  EventLog log{seg, kv};
  EventLogSource src{log};
  FakeServer srv;
  SyncClient cli;
  uint64_t now = 1000;

  Rig() {
    g_events.clear();
    creds.begin();
    ylog::LogConfig c;
    c.deviceId = 1;
    c.bootId = 1;
    c.random32 = rnd32;
    c.clock = stampNow;
    log.begin(c);
    begin();
  }
  void begin() {
    Deps d;
    d.kv = &kv;
    d.creds = &creds;
    d.http = &srv;
    d.log = &src;
    d.random = rnd;
    d.event = onEvent;
    d.deviceId = "YM-A1B2C3D4E5F6";  // as printed by the firmware; sent in lower case
    d.fw = "3.2.0";
    d.sensors = sensorsFn;
    d.limits = limitsFn;
    CHECK(cli.begin(d));
  }
  void (*sensorsFn)(SensorSnapshot&) = nullptr;
  void (*limitsFn)(LimitsSnapshot&) = nullptr;
  void add(size_t n) {
    for (size_t i = 0; i < n; ++i)
      log.append(LogEventInput::make(ylog::EV_VALUE, 0, 0x11).measurement((int32_t)i, 1, 1), stampNow());
    log.flush();
  }
  LinkInput good() {
    LinkInput in;
    in.staConnected = true;
    in.rssi = -60;
    in.internet = true;
    in.timeTrust = 2;
    in.utc = 1700000000u + (uint32_t)(now / 1000);
    return in;
  }
  // Advance time in 1 s steps with the given link, counting requests.
  size_t run(uint32_t seconds, LinkInput in) {
    size_t ops = 0;
    for (uint32_t i = 0; i < seconds; ++i) {
      now += 1000;
      in.utc = 1700000000u + (uint32_t)(now / 1000);
      if (cli.tick(now, in) != Op::None) ++ops;
    }
    return ops;
  }
  size_t run(uint32_t seconds) { return run(seconds, good()); }
  FakeServer::Dev& dev() { return srv.devs["YM-a1b2c3d4e5f6"]; }
};

}  // namespace

TEST(sync_helpers) {
  CHECK(base64((const uint8_t*)"", 0) == "");
  CHECK(base64((const uint8_t*)"f", 1) == "Zg==");
  CHECK(base64((const uint8_t*)"fo", 2) == "Zm8=");
  CHECK(base64((const uint8_t*)"foo", 3) == "Zm9v");
  CHECK(base64((const uint8_t*)"foobar", 6) == "Zm9vYmFy");
  CHECK(validEmail("owner@example.com"));
  CHECK(validEmail("a.b+yacht@mail.example.org"));
  CHECK(!validEmail("owner@example"));
  CHECK(!validEmail("@example.com"));
  CHECK(!validEmail("a@@example.com"));
  CHECK(!validEmail("a b@example.com"));
  CHECK(!validEmail("a\"@example.com"));
  CHECK(!validEmail("a@ex..com"));
  CHECK(!validEmail("a@example.com."));
  char m[40];
  maskEmail("john@example.com", m, sizeof(m));
  CHECK(!strcmp(m, "j***@example.com"));
  std::string s;
  uint32_t v = 0;
  CHECK(jsonString("{\"a\" : \"x\\\"y\\u0041\"}", "a", s) && s == "x\"yA");
  CHECK(jsonU32("{\"ack_seq\": 4294967295}", "ack_seq", v) && v == 4294967295u);
  CHECK(!jsonU32("{\"ack_seq\": 4294967296}", "ack_seq", v));
  CHECK(!jsonU32("{\"ack_seq\":\"5\"}", "ack_seq", v));
  CHECK(jsonString("{\"x\":\"claim\",\"claim\":\"linked\"}", "claim", s) && s == "linked");  // key, not a value
}

TEST(sync_key_created_once_and_kept) {
  Rig r;
  CHECK(!strcmp(r.cli.status(r.now).deviceId, "YM-a1b2c3d4e5f6"));
  char key1[80], key2[80];
  CHECK(r.creds.get(ycred::CRED_SERVER_TOKEN, key1, sizeof(key1)));
  CHECK_EQ(strlen(key1), kKeyHexLen);
  r.begin();  // restart
  r.creds.get(ycred::CRED_SERVER_TOKEN, key2, sizeof(key2));
  CHECK(!strcmp(key1, key2));
  r.creds.factoryReset();  // factory reset keeps the key
  SyncClient::eraseBinding(r.kv);
  r.begin();
  r.creds.get(ycred::CRED_SERVER_TOKEN, key2, sizeof(key2));
  CHECK(!strcmp(key1, key2));
  CHECK(r.cli.unlink());  // so does unlink
  r.creds.get(ycred::CRED_SERVER_TOKEN, key2, sizeof(key2));
  CHECK(!strcmp(key1, key2));
  // Leftovers of 3.2.0 before the contract are removed.
  MemKvStore& kv = r.kv;
  kv.setStr("ym-cloud", "dev_uid", "9a46ee2b34eb747ca50566c86522f2d6");
  kv.setU8("ym-cloud", "reg", 1);
  r.begin();
  CHECK(!kv.has("ym-cloud", "dev_uid"));
  CHECK(!kv.has("ym-cloud", "reg"));
}

TEST(sync_waits_for_trusted_time_and_station) {
  Rig r;
  LinkInput in = r.good();
  in.timeTrust = 0;
  CHECK_EQ(r.run(120, in), 0u);
  in = r.good();
  in.staConnected = false;
  CHECK_EQ(r.run(120, in), 0u);
  in = r.good();
  in.internet = false;
  CHECK_EQ(r.run(120, in), 0u);
  CHECK(r.srv.paths.empty());
  r.run(1);
  CHECK_EQ(r.srv.count("/api/v1/device/register"), 1u);
  CHECK(r.cli.status(r.now).registered);
}

TEST(sync_request_bodies_and_headers_follow_the_contract) {
  Rig r;
  r.add(3);
  r.run(62);
  CHECK_EQ(r.srv.paths.size(), 3u);  // register, log, heartbeat
  char key[80];
  r.creds.get(ycred::CRED_SERVER_TOKEN, key, sizeof(key));
  CHECK(r.srv.paths[0] == "/api/v1/device/register");
  CHECK(r.srv.bodies[0] == std::string("{\"device_id\":\"YM-a1b2c3d4e5f6\",\"key\":\"") + key + "\",\"fw\":\"3.2.0\"}");
  CHECK(r.srv.keys[0].empty());  // registration without the key header
  CHECK(r.srv.paths[1] == "/api/v1/device/log");
  CHECK(r.srv.bodies[1].rfind("{\"epoch\":" + std::to_string(r.log.epoch()) + ",\"records\":\"", 0) == 0);
  CHECK(r.srv.ids[1] == "YM-a1b2c3d4e5f6" && r.srv.keys[1] == key);
  CHECK(r.srv.paths[2] == "/api/v1/device/heartbeat");
  CHECK(r.srv.bodies[2].find("\"log_used_pct\":7") != std::string::npos);
  CHECK(r.srv.bodies[2].find("\"time_trust\":2") != std::string::npos);
  CHECK(r.srv.bodies[2].find("\"rssi\":-60") != std::string::npos);
  CHECK_EQ(r.cli.status(r.now).serverTimeUtc, r.srv.now);
  // Next run: the same key is "known".
  r.begin();
  r.run(1);
  CHECK_EQ(r.srv.count("/api/v1/device/register"), 2u);
  CHECK(r.cli.status(r.now).registered);
}

TEST(sync_registers_then_sends_batches_after_a_minute_of_good_signal) {
  Rig r;
  r.add(450);
  r.run(1);  // registration does not wait for the good-link minute
  CHECK_EQ(r.srv.count("/api/v1/device/register"), 1u);
  r.run(50);
  CHECK_EQ(r.srv.batches, 0u);  // signal good for less than a minute
  r.run(15);
  CHECK_EQ(r.srv.batches, 3u);  // 200 + 200 + 50
  CHECK_EQ(r.srv.maxBatch, kBatchMax);
  CHECK_EQ(r.dev().seqs.size(), r.log.nextSeq() - 1);
  CHECK_EQ(r.log.stats().unsent, 0u);
  CHECK_EQ(r.log.stats().sentSeq, r.log.nextSeq() - 1);
  CHECK_EQ(countEvents(ylog::EV_SERVER_CONNECTED), 1u);
  CHECK(r.cli.status(r.now).lastSendUtc != 0);
}

TEST(sync_weak_signal_blocks_batches) {
  Rig r;
  r.add(10);
  LinkInput in = r.good();
  in.rssi = -76;
  r.run(300, in);
  CHECK_EQ(r.srv.batches, 0u);
  for (int i = 0; i < 5; ++i) {  // signal dips break the minute
    r.run(40);
    r.run(1, in);
  }
  CHECK_EQ(r.srv.batches, 0u);
  r.run(61);
  CHECK_EQ(r.srv.batches, 1u);
}

TEST(sync_heartbeat_every_five_minutes) {
  Rig r;
  r.run(61);
  CHECK_EQ(r.srv.count("/api/v1/device/heartbeat"), 1u);
  r.run(299);
  CHECK_EQ(r.srv.count("/api/v1/device/heartbeat"), 1u);
  r.run(2);
  CHECK_EQ(r.srv.count("/api/v1/device/heartbeat"), 2u);
  r.run(600);
  CHECK_EQ(r.srv.count("/api/v1/device/heartbeat"), 4u);
}

TEST(sync_retries_back_off_1_2_4_to_30_minutes) {
  Rig r;
  r.add(5);
  r.run(61);
  CHECK_EQ(r.log.stats().unsent, 0u);
  r.add(5);
  r.srv.down = 503;
  std::vector<uint64_t> at;
  size_t seen = r.srv.paths.size();
  for (int s = 0; s < 4 * 3600; ++s) {
    r.run(1);
    if (r.srv.paths.size() != seen) {
      seen = r.srv.paths.size();
      at.push_back(r.now / 1000);
    }
  }
  CHECK(at.size() >= 8);
  const uint64_t expect[] = {60, 120, 240, 480, 960, 1800, 1800};
  for (size_t i = 0; i + 1 < at.size() && i < 7; ++i) CHECK_EQ(at[i + 1] - at[i], expect[i]);
  CHECK_EQ(countEvents(ylog::EV_SERVER_LOST), 1u);
  CHECK(r.cli.status(r.now).retryInS > 0);
  CHECK_EQ(r.cli.status(r.now).lastStatus, 503);
  r.srv.down = 0;  // server back: next retry delivers, back-off resets
  r.run(1801);
  CHECK_EQ(r.log.stats().unsent, 0u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_CONNECTED), 2u);
  CHECK_EQ(r.cli.status(r.now).retryInS, 0u);
}

TEST(sync_broken_connection_resends_without_losing_records) {
  Rig r;
  r.add(250);
  r.run(60);  // registered, minute not over yet
  r.srv.loseAnswer = true;  // first batch stored by the server, answer lost
  r.run(1);
  CHECK_EQ(r.srv.batches, 1u);
  CHECK_EQ(r.log.stats().sentSeq, 0u);  // cursor moves only after an answer
  r.run(60);
  r.run(5);
  CHECK_EQ(r.log.stats().unsent, 0u);
  CHECK_EQ(r.srv.duplicates, 200u);     // resent; the server keeps each seq once
  CHECK_EQ(r.dev().seqs.size(), r.log.nextSeq() - 1);
  r.add(3);
  LinkInput off = r.good();
  off.staConnected = false;
  off.rssi = 0;
  CHECK_EQ(r.run(600, off), 0u);
  r.run(59);
  CHECK_EQ(r.log.stats().unsent, 3u);   // waits for a minute of good signal again
  r.run(3);
  CHECK_EQ(r.log.stats().unsent, 0u);
}

TEST(sync_ack_moves_sent_seq_only_forward_and_within_batch) {
  struct Liar : FakeServer {
    uint32_t ackValue = 0;
    HttpResult post(const char* path, const char* id, const char* key, const std::string& json) override {
      HttpResult r = FakeServer::post(path, id, key, json);
      if (!strcmp(path, "/api/v1/device/log") && r.status == 200) r.body = "{\"ack_seq\":" + std::to_string(ackValue) + "}";
      return r;
    }
  };
  Rig r;
  Liar liar;
  Deps d;
  d.kv = &r.kv;
  d.creds = &r.creds;
  d.http = &liar;
  d.log = &r.src;
  d.random = rnd;
  d.event = onEvent;
  d.deviceId = "YM-A1B2C3D4E5F6";  // as printed by the firmware; sent in lower case
  d.fw = "3.2.0";
  SyncClient c;
  CHECK(c.begin(d));
  r.add(300);
  uint64_t now = 0;
  LinkInput in = r.good();
  auto step = [&](int s) {
    for (int i = 0; i < s; ++i) c.tick(now += 1000, in);
  };
  liar.ackValue = 100000;  // beyond the batch: clipped to the last record sent
  step(61);
  CHECK_EQ(r.log.stats().sentSeq, 200u);
  liar.ackValue = 150;  // backwards: ignored, counted as a failed request
  size_t before = liar.batches;
  step(1);
  CHECK_EQ(liar.batches, before + 1);
  CHECK_EQ(r.log.stats().sentSeq, 200u);
  CHECK(c.status(now).retryInS > 0);
  liar.ackValue = 250;  // partial ack: the rest goes in the next batch
  step(61);
  CHECK_EQ(r.log.stats().sentSeq, 250u);
}

TEST(sync_new_epoch_after_log_clear) {
  Rig r;
  r.add(20);
  r.run(62);
  uint32_t e1 = r.log.epoch();
  CHECK_EQ(r.log.stats().unsent, 0u);
  r.log.clear();
  r.add(5);
  CHECK(r.log.epoch() != e1);
  r.run(2);
  CHECK_EQ(r.log.stats().unsent, 0u);
  CHECK_EQ(r.dev().epoch, r.log.epoch());
  CHECK_EQ(r.dev().seqs.size(), 6u);  // LOG_CLEARED + 5
}

// Rig time and the fake server's clock run together (in.utc = 1700000000 + now/1000).
static void syncClock(Rig& r) { r.srv.now = 1700000000u + (uint32_t)(r.now / 1000); }

static size_t runSynced(Rig& r, uint32_t seconds, LinkInput in) {
  size_t ops = 0;
  for (uint32_t i = 0; i < seconds; ++i) {
    syncClock(r);
    ops += r.run(1, in);
  }
  return ops;
}
static size_t runSynced(Rig& r, uint32_t seconds) { return runSynced(r, seconds, r.good()); }

TEST(sync_claim_email_sent_then_heartbeat_at_once) {
  Rig r;
  runSynced(r, 1);
  CHECK(r.cli.requestClaim("bad-email") == ClaimResult::Invalid);
  CHECK(r.cli.requestClaim("owner@example.com") == ClaimResult::Queued);
  LinkInput weak = r.good();
  weak.rssi = -85;  // the owner waits: neither claim nor the heartbeat after it need the good-link minute
  runSynced(r, 1, weak);
  Status s = r.cli.status(r.now);
  CHECK(s.claimResult == ClaimResult::Sent);
  CHECK(s.claim == Claim::Pending);
  CHECK(!strcmp(s.email, "o***@example.com"));
  CHECK_EQ(s.claimSentAt, r.srv.now);
  CHECK(r.srv.bodies.back() == "{\"email\":\"owner@example.com\"}");
  size_t hb = r.srv.count("/api/v1/device/heartbeat");
  runSynced(r, 1, weak);
  CHECK_EQ(r.srv.count("/api/v1/device/heartbeat"), hb + 1);  // status refreshed right after the button
  CHECK(r.cli.status(r.now).claim == Claim::Pending);
  r.begin();  // kept over a restart, with the sending time
  CHECK(r.cli.status(r.now).claim == Claim::Pending);
  CHECK_EQ(r.cli.status(r.now).claimSentAt, s.claimSentAt);
}

TEST(sync_heartbeat_linked_and_removed_on_the_website) {
  Rig r;
  runSynced(r, 1);
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 2);
  r.dev().linked = true;  // the owner pressed "Connect this yacht"
  runSynced(r, 301);
  Status s = r.cli.status(r.now);
  CHECK(s.claim == Claim::Linked);
  CHECK(!strcmp(s.email, "o***@example.com"));
  r.begin();
  CHECK(r.cli.status(r.now).claim == Claim::Linked);
  r.dev().linked = false;  // yacht removed on the website
  r.dev().pendingEmail.clear();
  runSynced(r, 301);
  s = r.cli.status(r.now);
  CHECK(s.claim == Claim::None);
  CHECK(s.email[0] == 0 && s.claimSentAt == 0);
  // Older server without the new fields: the state is left alone.
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 2);
  r.srv.newFields = false;
  runSynced(r, 301);
  CHECK(r.cli.status(r.now).claim == Claim::Pending);
}

TEST(sync_claim_limit_mail_and_resend) {
  Rig r;
  runSynced(r, 1);
  // 502: the e-mail did not go out. The board repeats the claim by itself after 60 s with the same address.
  r.srv.mailStatus = 502;
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 1);
  Status s = r.cli.status(r.now);
  CHECK(s.claimResult == ClaimResult::MailNotSent);
  CHECK(s.claim == Claim::None);
  CHECK_EQ(s.claimRetryInS, 60u);
  CHECK_EQ(s.retryInS, 0u);  // the register / log / heartbeat pause is not touched
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), 1u);
  r.srv.mailStatus = 0;
  runSynced(r, 60);
  s = r.cli.status(r.now);
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), 2u);
  CHECK(s.claimResult == ClaimResult::Sent);
  CHECK_EQ(s.claimRetryInS, 0u);
  CHECK(r.srv.bodies.back() == "{\"email\":\"owner@example.com\"}");
  uint32_t first = s.claimSentAt;
  // Same address again within 10 minutes: the server says already_sent and keeps the first time.
  runSynced(r, 60);
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 1);
  CHECK(r.cli.status(r.now).claimResult == ClaimResult::Sent);
  CHECK_EQ(r.cli.status(r.now).claimSentAt, first);
  // Resend too early: 429, repeated by the board after 60, 120, 240 s ("resend" kept), then the window is over.
  CHECK(r.cli.requestClaim("", true) == ClaimResult::Queued);  // "" = the last address of this run
  runSynced(r, 1);
  s = r.cli.status(r.now);
  CHECK(s.claimResult == ClaimResult::TooMany);
  CHECK_EQ(s.claimRetryInS, 60u);
  CHECK(r.srv.bodies.back() == "{\"email\":\"owner@example.com\",\"resend\":true}");
  size_t claims = r.srv.count("/api/v1/device/claim");
  runSynced(r, 600);
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), claims + 3);
  for (size_t i = r.srv.paths.size(); i-- > 0;)  // the last repeat kept "resend"
    if (r.srv.paths[i] == "/api/v1/device/claim") {
      CHECK(r.srv.bodies[i] == "{\"email\":\"owner@example.com\",\"resend\":true}");
      break;
    }
  CHECK(r.cli.status(r.now).claimResult == ClaimResult::TooMany);
  // Pressed again: at once, not after the waiting repeat.
  r.cli.requestClaim("", true);
  runSynced(r, 1);
  s = r.cli.status(r.now);
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), claims + 4);
  CHECK(s.claimResult == ClaimResult::Sent);
  CHECK(s.claimSentAt > first);
  CHECK_EQ(s.claimRetryInS, 0u);
  // Daily limit (3 e-mails): 429, repeated on the schedule.
  runSynced(r, 601);
  r.cli.requestClaim("other@example.com");
  runSynced(r, 1);
  CHECK(r.cli.status(r.now).claimResult == ClaimResult::Sent);
  r.cli.requestClaim("third@example.com");
  runSynced(r, 1);
  s = r.cli.status(r.now);
  CHECK(s.claimResult == ClaimResult::TooMany);
  CHECK_EQ(s.claimRetryInS, 60u);
  // Unlink ends the waiting repeat.
  claims = r.srv.count("/api/v1/device/claim");
  r.cli.unlink();
  runSynced(r, 120);
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), claims);
  CHECK_EQ(r.cli.status(r.now).claimRetryInS, 0u);
  // Resend with nothing sent in this run (after a restart) is refused locally.
  r.cli = SyncClient();
  r.begin();
  CHECK(r.cli.requestClaim("", true) == ClaimResult::Invalid);
}

TEST(sync_unlink_is_local_only) {
  Rig r;
  runSynced(r, 1);
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 2);
  r.add(10);
  runSynced(r, 70);
  uint32_t sent = r.log.stats().sentSeq;
  size_t reqs = r.srv.paths.size();
  CHECK(r.cli.unlink());
  Status s = r.cli.status(r.now);
  CHECK(s.claim == Claim::None && s.email[0] == 0 && s.registered && s.claimSentAt == 0);
  CHECK_EQ(r.srv.paths.size(), reqs);
  CHECK_EQ(r.log.stats().sentSeq, sent);
  CHECK(!r.kv.has("ym-cloud", "email"));
  CHECK(!r.kv.has("ym-cloud", "sent_at"));
}

TEST(sync_register_409_when_linked_with_another_key) {
  Rig r;
  r.srv.devs["YM-a1b2c3d4e5f6"].key = std::string(64, 'a');  // registered and linked earlier with another key
  r.srv.devs["YM-a1b2c3d4e5f6"].linked = true;
  r.add(5);
  r.run(1);
  Status s = r.cli.status(r.now);
  CHECK(!s.registered && s.conflict);
  CHECK_EQ(s.lastStatus, 409);
  r.cli.requestClaim("owner@example.com");  // cannot be sent: registration refused
  r.run(1);
  CHECK(r.cli.status(r.now).claimResult == ClaimResult::Conflict);
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), 0u);
  CHECK_EQ(r.srv.count("/api/v1/device/log"), 0u);
  // The owner removes the yacht on the website: next retry registers and sends.
  r.srv.devs.erase("YM-a1b2c3d4e5f6");
  r.run(200);
  s = r.cli.status(r.now);
  CHECK(s.registered && !s.conflict);
  CHECK_EQ(r.log.stats().unsent, 0u);
}

TEST(sync_unknown_key_registers_again) {
  Rig r;
  r.run(62);
  r.srv.devs.erase("YM-a1b2c3d4e5f6");  // server lost the device
  r.add(1);
  r.run(1);
  CHECK(!r.cli.status(r.now).registered);
  r.run(61);  // back-off, then registration
  CHECK(r.cli.status(r.now).registered);
  r.run(2);
  CHECK_EQ(r.log.stats().unsent, 0u);
}

TEST(sync_claim_fails_cleanly_without_server) {
  Rig r;
  r.srv.down = -1;
  r.cli.requestClaim("owner@example.com");
  r.run(1);
  CHECK(r.cli.status(r.now).claimResult == ClaimResult::Failed);
  CHECK_EQ(r.cli.status(r.now).lastStatus, -1);
  r.run(30);
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), 0u);
}

// Heartbeat: device_utc (controller time, 0 = none) and time_source (0 none, 1 manual, 2 internet) are added,
// all other fields stay.
TEST(sync_heartbeat_device_time_fields) {
  Rig r;
  r.run(62);
  CHECK_EQ(r.srv.count("/api/v1/device/heartbeat"), 1u);
  std::string hb;
  for (size_t i = 0; i < r.srv.paths.size(); ++i)
    if (r.srv.paths[i] == "/api/v1/device/heartbeat") hb = r.srv.bodies[i];
  uint32_t v = 0;
  CHECK(jsonU32(hb, "device_utc", v));
  CHECK(v > 1700000000u && v <= 1700000000u + (uint32_t)(r.now / 1000));
  CHECK(jsonU32(hb, "time_source", v) && v == 2);
  std::string s;
  CHECK(jsonString(hb, "fw", s) && s == "3.2.0");
  CHECK(jsonU32(hb, "uptime_s", v) && jsonU32(hb, "log_used_pct", v) && jsonU32(hb, "time_trust", v) && v == 2);
  CHECK(hb.find("\"rssi\":-60") != std::string::npos);
  // Time set by hand, then a heartbeat with the time not known.
  for (int k = 0; k < 2; ++k) {
    Rig m;
    LinkInput in = m.good();
    in.timeTrust = 1;
    for (int i = 0; i < 70; ++i) {
      m.now += 1000;
      in.utc = k ? 0 : 1700000000u + (uint32_t)(m.now / 1000);
      m.cli.tick(m.now, in);
    }
    std::string b;
    for (size_t i = 0; i < m.srv.paths.size(); ++i)
      if (m.srv.paths[i] == "/api/v1/device/heartbeat") b = m.srv.bodies[i];
    CHECK(!b.empty());
    CHECK(jsonU32(b, "time_source", v) && v == (k ? 0u : 1u));
    CHECK(jsonU32(b, "device_utc", v) && (k ? v == 0 : v > 1700000000u));
    CHECK(jsonU32(b, "time_trust", v) && v == 1);
  }
}

// Heartbeat "sensors" (D80): a snapshot of the current smoothed readings, null for a sensor not connected.
TEST(sync_heartbeat_sensors_snapshot) {
  CHECK(milliText(12345, 2) == "12.35");
  CHECK(milliText(12344, 2) == "12.34");
  CHECK(milliText(0, 2) == "0.00");
  CHECK(milliText(-1500, 1) == "-1.5");
  CHECK(milliText(-40, 1) == "0.0");  // -0.04 rounds to 0.0, no "-0.0"
  CHECK(milliText(21456, 1) == "21.5");
  CHECK(milliText(7, 2) == "0.01");
  SensorSnapshot none;
  CHECK(sensorsJson(none) == "{\"water\":null,\"pump\":null,\"current_a\":null,\"voltage_v\":null,"
                             "\"temp_c\":null,\"humidity_pct\":null}");
  SensorSnapshot all;
  all.hasWater = true;
  all.wet = true;
  all.hasPump = true;
  all.pumpOn = true;
  all.hasCurrent = true;
  all.currentMa = 7480;
  all.hasVoltage = true;
  all.voltageMv = 12610;
  all.hasTemp = true;
  all.tempMc = -2350;
  all.hasHumidity = true;
  all.humidityMilli = 61240;
  CHECK(sensorsJson(all) == "{\"water\":\"water\",\"pump\":\"on\",\"current_a\":7.48,\"voltage_v\":12.61,"
                            "\"temp_c\":-2.4,\"humidity_pct\":61.2}");
  all.wet = false;
  all.pumpOn = false;
  CHECK(sensorsJson(all).find("\"water\":\"dry\",\"pump\":\"off\"") != std::string::npos);

  // Without a snapshot source: the object is there, all null; the other fields stay.
  Rig r;
  r.run(62);
  std::string hb;
  for (size_t i = 0; i < r.srv.paths.size(); ++i)
    if (r.srv.paths[i] == "/api/v1/device/heartbeat") hb = r.srv.bodies[i];
  CHECK(hb.find(",\"sensors\":" + sensorsJson(none) + "}") != std::string::npos);
  uint32_t v = 0;
  CHECK(jsonU32(hb, "device_utc", v) && jsonU32(hb, "time_source", v) && jsonU32(hb, "time_trust", v));
  CHECK(jsonU32(hb, "uptime_s", v) && jsonU32(hb, "log_used_pct", v));
  CHECK(hb.find("\"fw\":\"3.2.0\"") != std::string::npos && hb.find("\"rssi\":-60") != std::string::npos);
  CHECK_EQ(hb.back(), '}');

  // With a source: read at each heartbeat, current values.
  static int calls = 0;
  calls = 0;
  Rig s;
  s.sensorsFn = [](SensorSnapshot& o) {
    ++calls;
    o.hasVoltage = true;
    o.voltageMv = 12600 + calls * 100;
    o.hasPump = true;
    o.hasCurrent = true;
    o.currentMa = 30;
    o.hasWater = true;
  };
  s.cli = SyncClient();
  s.begin();
  s.run(62);
  CHECK_EQ(calls, 1);
  std::string b1;
  for (size_t i = 0; i < s.srv.paths.size(); ++i)
    if (s.srv.paths[i] == "/api/v1/device/heartbeat") b1 = s.srv.bodies[i];
  CHECK(b1.find("\"sensors\":{\"water\":\"dry\",\"pump\":\"off\",\"current_a\":0.03,\"voltage_v\":12.70,"
                "\"temp_c\":null,\"humidity_pct\":null}") != std::string::npos);
  s.run(300);
  CHECK_EQ(calls, 2);
  std::string b2 = s.srv.bodies.back();
  CHECK(b2.find("\"voltage_v\":12.80") != std::string::npos);
}

// ---------- heartbeat "limits" (D105) ----------

TEST(sync_limits_json) {
  LimitsSnapshot none;
  CHECK(limitsJson(none) == "{}");
  LimitsSnapshot v;
  v.hasVolt = true;
  v.vLowMv = 10800;
  v.vHighMv = 15000;
  CHECK(limitsJson(v) == "{\"v_low\":10.80,\"v_high\":15.00}");
  LimitsSnapshot t;
  t.temps = 2;
  t.tempCh[0] = 1;
  t.tempCh[1] = 3;
  t.tLowC10 = -100;
  t.tHighC10 = 605;
  CHECK(limitsJson(t) == "{\"temps\":[{\"ch\":1,\"name\":\"T1\",\"low\":-10.0,\"high\":60.5},"
                         "{\"ch\":3,\"name\":\"T3\",\"low\":-10.0,\"high\":60.5}]}");
  t.hasVolt = true;
  t.vLowMv = 21600;
  t.vHighMv = 30000;
  t.temps = 1;
  CHECK(limitsJson(t) == "{\"v_low\":21.60,\"v_high\":30.00,\"temps\":[{\"ch\":1,\"name\":\"T1\",\"low\":-10.0,"
                         "\"high\":60.5}]}");
}

static LimitsSnapshot g_lim;
static int g_limCalls = 0;
static void limitsFake(LimitsSnapshot& o) {
  ++g_limCalls;
  o = g_lim;
}
static std::vector<std::string> heartbeats(Rig& r) {
  std::vector<std::string> out;
  for (size_t i = 0; i < r.srv.paths.size(); ++i)
    if (r.srv.paths[i] == "/api/v1/device/heartbeat") out.push_back(r.srv.bodies[i]);
  return out;
}
static bool hasLimits(const std::string& b) { return b.find(",\"limits\":") != std::string::npos; }

TEST(sync_limits_first_heartbeat_then_on_change_and_every_6_hours) {
  g_lim = LimitsSnapshot();
  g_lim.hasVolt = true;
  g_lim.vLowMv = 10800;
  g_lim.vHighMv = 15000;
  g_lim.temps = 1;
  g_lim.tempCh[0] = 1;
  g_lim.tLowC10 = -100;
  g_lim.tHighC10 = 600;
  Rig r;
  r.limitsFn = limitsFake;
  r.cli = SyncClient();
  r.begin();
  r.run(62);
  auto hb = heartbeats(r);
  CHECK_EQ(hb.size(), 1u);
  CHECK(hb[0].find(",\"sensors\":" + sensorsJson(SensorSnapshot()) + ",\"limits\":" + limitsJson(g_lim) + "}") !=
        std::string::npos);
  // Not in the next heartbeats.
  r.run(3 * 300);
  hb = heartbeats(r);
  CHECK_EQ(hb.size(), 4u);
  for (size_t i = 1; i < hb.size(); ++i) CHECK(!hasLimits(hb[i]));
  // Page saved without a change: no extra heartbeat.
  r.cli.limitsChanged();
  CHECK_EQ(r.run(5), 0u);
  // Page saved with a new threshold: a heartbeat at once, with the new limits.
  g_lim.vLowMv = 11000;
  r.cli.limitsChanged();
  CHECK_EQ(r.run(1), 1u);
  hb = heartbeats(r);
  CHECK_EQ(hb.size(), 5u);
  CHECK(hb.back().find("\"limits\":{\"v_low\":11.00,") != std::string::npos);
  r.run(300);
  CHECK(!hasLimits(heartbeats(r).back()));
  // A sensor connected (or a name changed from serial): in the next regular heartbeat.
  g_lim.temps = 2;
  g_lim.tempCh[1] = 2;
  r.run(300);
  CHECK(heartbeats(r).back().find("\"name\":\"T2\"") != std::string::npos);
  // Refresh: once in 6 hours (at the first heartbeat after that), none in between.
  size_t from = heartbeats(r).size();
  r.run(6 * 3600 + 300);
  hb = heartbeats(r);
  size_t with = 0;
  for (size_t i = from; i < hb.size(); ++i) with += hasLimits(hb[i]);
  CHECK_EQ(with, 1u);
  CHECK(hasLimits(hb.back()) || hasLimits(hb[hb.size() - 2]));
}

TEST(sync_limits_repeat_until_a_heartbeat_is_accepted_and_after_restart) {
  g_lim = LimitsSnapshot();
  g_lim.temps = 1;
  g_lim.tempCh[0] = 4;
  g_lim.tLowC10 = 0;
  g_lim.tHighC10 = 400;
  Rig r;
  r.limitsFn = limitsFake;
  r.cli = SyncClient();
  r.begin();
  r.run(1);  // registered
  r.srv.down = -1;  // then heartbeats fail (no connection)
  r.run(61 + 120);
  auto hb = heartbeats(r);
  CHECK(!hb.empty());
  for (auto& b : hb) CHECK(hasLimits(b));
  size_t failed = hb.size();
  r.srv.down = 0;
  r.run(30 * 60);
  hb = heartbeats(r);
  CHECK(hb.size() > failed + 2);
  CHECK(hasLimits(hb[failed]));  // the first accepted one carries them
  for (size_t i = failed + 1; i < hb.size(); ++i) CHECK(!hasLimits(hb[i]));
  // Restart: in the first heartbeat again.
  r.cli = SyncClient();
  r.begin();
  size_t before = heartbeats(r).size();
  r.run(62);
  hb = heartbeats(r);
  CHECK(hb.size() > before && hasLimits(hb[before]));
  // Without a source: never.
  Rig n;
  n.run(62 + 6 * 3600);
  for (auto& b : heartbeats(n)) CHECK(!hasLimits(b));
}

// ---------- link status on the Cloud screen, fast heartbeat (D87) ----------

static size_t hbIn(Rig& r, uint32_t seconds) {
  size_t before = r.srv.count("/api/v1/device/heartbeat");
  runSynced(r, seconds);
  return r.srv.count("/api/v1/device/heartbeat") - before;
}

TEST(sync_link_pending_shows_typed_address_and_heartbeat_every_30_s_for_15_min) {
  Rig r;
  runSynced(r, 61);  // registered, good signal, first heartbeat
  CHECK_EQ(r.cli.status(r.now).heartbeatEveryS, 300u);
  r.cli.requestClaim("Owner.Name@example.com");
  runSynced(r, 2);  // claim, then a heartbeat at once
  Status s = r.cli.status(r.now);
  CHECK(s.claim == Claim::Pending);
  CHECK(!strcmp(s.sentTo, "Owner.Name@example.com"));  // as typed, RAM only
  CHECK(!strcmp(s.email, "O***@example.com"));
  CHECK_EQ(s.heartbeatEveryS, 30u);
  size_t n = hbIn(r, 300);  // 5 minutes: every 30 s
  CHECK(n >= 9 && n <= 11);
  n = hbIn(r, 600);  // up to 15 minutes after the button
  CHECK(n >= 19 && n <= 21);
  n = hbIn(r, 600);  // then the normal period, although still pending
  CHECK(n >= 1 && n <= 3);
  CHECK(r.cli.status(r.now).claim == Claim::Pending);
  CHECK_EQ(r.cli.status(r.now).heartbeatEveryS, 300u);
}

TEST(sync_linked_returns_to_normal_period_at_once) {
  Rig r;
  runSynced(r, 61);
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 62);
  CHECK_EQ(r.cli.status(r.now).heartbeatEveryS, 30u);
  r.dev().linked = true;  // the owner confirmed
  for (int i = 0; i < 31 && r.cli.status(r.now).claim != Claim::Linked; ++i) runSynced(r, 1);
  Status s = r.cli.status(r.now);
  CHECK(s.claim == Claim::Linked);
  CHECK(!strcmp(s.email, "o***@example.com"));
  CHECK(s.sentTo[0] == 0);
  CHECK_EQ(s.heartbeatEveryS, 300u);
  CHECK(hbIn(r, 299) == 0);  // nothing more for five minutes
  CHECK(hbIn(r, 2) == 1);
  r.begin();  // kept over a restart
  CHECK(r.cli.status(r.now).claim == Claim::Linked);
  CHECK(!strcmp(r.cli.status(r.now).email, "o***@example.com"));
}

TEST(sync_fast_for_five_minutes_after_the_button_even_without_pending) {
  Rig r;
  runSynced(r, 61);
  r.cli.requestClaim("owner@example.com");
  r.srv.newFields = false;  // older server: nothing about the link in the heartbeat
  runSynced(r, 2);
  CHECK(r.cli.status(r.now).claim == Claim::Pending);  // from the claim answer; left alone
  r.srv.newFields = true;
  r.dev().pendingEmail.clear();  // the server reports: not linked, nothing pending
  size_t n = hbIn(r, 290);       // still every 30 s until 5 minutes after the button
  CHECK(r.cli.status(r.now).claim == Claim::None);
  CHECK(n >= 9 && n <= 10);
  n = hbIn(r, 600);
  CHECK(n >= 1 && n <= 3);  // then the normal period
  CHECK_EQ(r.cli.status(r.now).heartbeatEveryS, 300u);
}

TEST(sync_pending_after_restart_masked_address_and_new_fast_stretch) {
  Rig r;
  runSynced(r, 61);
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 2);
  r.begin();  // restart: state and masked address from NVS, typed address gone
  Status s = r.cli.status(r.now);
  CHECK(s.claim == Claim::Pending);
  CHECK(!strcmp(s.email, "o***@example.com"));
  CHECK(s.sentTo[0] == 0);
  runSynced(r, 61);  // registers again; first heartbeat after the good-signal minute
  CHECK_EQ(r.cli.status(r.now).heartbeatEveryS, 30u);
  size_t n = hbIn(r, 840);
  CHECK(n >= 26 && n <= 29);
  n = hbIn(r, 600);
  CHECK(n >= 1 && n <= 3);
}

TEST(sync_removed_on_the_website_clears_state_and_nvs) {
  Rig r;
  runSynced(r, 61);
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 2);
  r.dev().linked = true;
  runSynced(r, 31);
  CHECK(r.cli.status(r.now).claim == Claim::Linked);
  r.dev().linked = false;  // yacht removed on the website
  r.dev().pendingEmail.clear();
  runSynced(r, 301);
  Status s = r.cli.status(r.now);
  CHECK(s.claim == Claim::None);
  CHECK(s.email[0] == 0 && s.sentTo[0] == 0 && s.claimSentAt == 0);
  CHECK_EQ(s.heartbeatEveryS, 300u);
  r.begin();  // nothing left in NVS
  s = r.cli.status(r.now);
  CHECK(s.claim == Claim::None && s.email[0] == 0 && s.claimSentAt == 0);
  // Pending -> link expired on the server: also back to not linked.
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 2);
  CHECK(r.cli.status(r.now).claim == Claim::Pending);
  r.dev().pendingEmail.clear();
  runSynced(r, 31);
  CHECK(r.cli.status(r.now).claim == Claim::None);
  CHECK(r.cli.status(r.now).claimSentAt == 0);
}

TEST(sync_pending_set_by_the_server_starts_fast_heartbeat) {
  Rig r;
  runSynced(r, 61);
  r.dev().pendingEmail = "owner@example.com";  // e.g. sent before this device kept state
  runSynced(r, 301);
  Status s = r.cli.status(r.now);
  CHECK(s.claim == Claim::Pending);
  CHECK(!strcmp(s.email, "o***@example.com"));
  CHECK(s.sentTo[0] == 0);
  CHECK_EQ(s.heartbeatEveryS, 30u);
  // Unlink on the page: local state gone, normal period.
  r.cli.unlink();
  r.dev().pendingEmail.clear();
  runSynced(r, 31);
  CHECK(r.cli.status(r.now).claim == Claim::None);
  CHECK_EQ(r.cli.status(r.now).heartbeatEveryS, 300u);
}

// ---------- 403 answers (D102) ----------

namespace {
const char* kLimit = "{\"detail\":\"Limit reached\"}";
const char* kNotAvailable = "{\"detail\":\"Not available\"}";
}  // namespace

TEST(sync_claim_403_limit_reached_keeps_registration_and_connection) {
  Rig r;
  runSynced(r, 1);
  CHECK(r.cli.status(r.now).connected);
  size_t reg = r.srv.count("/api/v1/device/register");
  r.srv.claim403 = kLimit;
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 1);
  Status s = r.cli.status(r.now);
  CHECK(s.claimResult == ClaimResult::Limit);
  CHECK_EQ(s.lastStatus, 403);
  CHECK(s.registered && s.connected && !s.blocked && s.claim == Claim::None);
  CHECK_EQ(s.retryInS, 0u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_LOST), 0u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 0u);
  runSynced(r, 120);
  CHECK_EQ(r.srv.count("/api/v1/device/register"), reg);  // no new registration
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), 1u);      // sent once, not repeated
}

TEST(sync_claim_403_not_available_enters_blocked_and_retries_every_6_hours) {
  Rig r;
  runSynced(r, 1);
  size_t reg = r.srv.count("/api/v1/device/register");
  r.srv.deny403 = kNotAvailable;  // the device is blocked on the server: every keyed request gets it
  r.cli.requestClaim("owner@example.com");
  runSynced(r, 1);
  Status s = r.cli.status(r.now);
  CHECK(s.claimResult == ClaimResult::Blocked);
  CHECK(s.blocked && s.registered && s.connected);
  CHECK_EQ(s.lastStatus, 403);
  CHECK(s.retryInS > 6 * 3600 - 5 && s.retryInS <= 6 * 3600);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 1u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_LOST), 0u);
  CHECK(r.kv.has("ym-cloud", "blocked"));
  // No requests for 6 hours, also with records to send and "Check now".
  r.add(5);
  size_t reqs = r.srv.paths.size();
  r.cli.requestHeartbeat();
  CHECK_EQ(r.run(6 * 3600 - 10), 0u);
  CHECK_EQ(r.srv.paths.size(), reqs);
  // Then one try; still blocked: no second event, the next try 6 hours later.
  CHECK_EQ(r.run(20), 1u);
  CHECK_EQ(r.srv.paths.size(), reqs + 1);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 1u);
  CHECK_EQ(r.run(6 * 3600 - 30), 0u);
  CHECK_EQ(r.run(40), 1u);
  CHECK_EQ(r.srv.count("/api/v1/device/register"), reg);  // the key is known: never registers again
  CHECK_EQ(countEvents(ylog::EV_SERVER_LOST), 0u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_UNBLOCKED), 0u);
}

TEST(sync_blocked_exit_on_the_next_normal_answer) {
  Rig r;
  runSynced(r, 62);
  r.srv.deny403 = kNotAvailable;
  r.cli.requestHeartbeat();
  r.run(1);  // heartbeat gets 403 Not available
  CHECK(r.cli.status(r.now).blocked);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 1u);
  r.add(3);
  r.srv.deny403.clear();  // unblocked on the server
  r.run(6 * 3600 + 5);
  Status s = r.cli.status(r.now);
  CHECK(!s.blocked);
  CHECK_EQ(countEvents(ylog::EV_SERVER_UNBLOCKED), 1u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 1u);
  CHECK(!r.kv.has("ym-cloud", "blocked"));
  CHECK_EQ(r.log.stats().unsent, 0u);  // the records went out after the exit
  // Exit event carries the status of the answer that ended the block.
  for (auto& e : g_events)
    if (e.first == ylog::EV_SERVER_UNBLOCKED) CHECK_EQ(e.second, 200);
}

TEST(sync_blocked_link_button_sends_at_once_and_can_end_it) {
  Rig r;
  runSynced(r, 1);
  r.srv.claim403 = kNotAvailable;  // this e-mail is blocked
  r.cli.requestClaim("bad@example.com");
  runSynced(r, 1);
  CHECK(r.cli.status(r.now).blocked);
  r.srv.claim403.clear();
  r.cli.requestClaim("owner@example.com");  // another address: goes out at once, not after 6 hours
  runSynced(r, 1);
  Status s = r.cli.status(r.now);
  CHECK(s.claimResult == ClaimResult::Sent && !s.blocked);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 1u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_UNBLOCKED), 1u);
}

TEST(sync_blocked_kept_over_restart_without_new_events) {
  Rig r;
  runSynced(r, 62);
  r.srv.deny403 = kNotAvailable;
  r.cli.requestHeartbeat();
  r.run(1);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 1u);
  r.cli = SyncClient();
  r.begin();  // restart: still blocked, checks again at once (registration, then the heartbeat)
  CHECK(r.cli.status(r.now).blocked);
  r.run(70);
  CHECK(r.cli.status(r.now).blocked);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 1u);    // registration "known" does not end the block
  CHECK_EQ(countEvents(ylog::EV_SERVER_UNBLOCKED), 0u);
  CHECK_EQ(r.srv.count("/api/v1/device/heartbeat"), 3u);  // first run, blocked one, after the restart
  // Unblocked while the board was off: one exit event after the restart.
  r.srv.deny403.clear();
  r.cli = SyncClient();
  r.begin();
  r.run(70);
  CHECK(!r.cli.status(r.now).blocked);
  CHECK_EQ(countEvents(ylog::EV_SERVER_UNBLOCKED), 1u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 1u);
}

TEST(sync_register_403_not_available_blocks_too) {
  Rig r;
  // A server that answers 403 Not available to registration too.
  struct BlockReg : Transport {
    HttpResult post(const char*, const char*, const char*, const std::string&) override {
      HttpResult h;
      h.status = 403;
      h.body = "{\"detail\":\"Not available\"}";
      return h;
    }
  } blk;
  Deps d;
  d.kv = &r.kv;
  d.creds = &r.creds;
  d.http = &blk;
  d.log = &r.src;
  d.random = rnd;
  d.event = onEvent;
  d.deviceId = "YM-A1B2C3D4E5F6";
  d.fw = "3.5.8";
  SyncClient c;
  CHECK(c.begin(d));
  LinkInput in = r.good();
  CHECK(c.tick(r.now, in) == Op::Register);
  Status s = c.status(r.now);
  CHECK(s.blocked && !s.registered && s.connected && !s.conflict);
  CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 1u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_LOST), 0u);
  CHECK(c.tick(r.now + 3600 * 1000, in) == Op::None);  // waits 6 hours
  CHECK(c.tick(r.now + kBlockedRetryMs + 1, in) == Op::Register);
}

TEST(sync_other_403_still_registers_again_with_back_off) {
  const char* bodies[] = {"{\"detail\":\"Forbidden\"}", "", "{\"detail\":\"limit reached\"}", "{\"status\":\"Not available\"}"};
  for (const char* b : bodies) {
    Rig r;
    runSynced(r, 62);
    CHECK(r.cli.status(r.now).connected);
    size_t reg = r.srv.count("/api/v1/device/register");
    r.srv.claimStatus = 403;
    r.srv.claimBody = b;
    r.cli.requestClaim("owner@example.com");
    r.run(1);
    Status s = r.cli.status(r.now);
    CHECK(s.claimResult == ClaimResult::Failed);
    CHECK(!s.registered && !s.connected && !s.blocked);
    CHECK_EQ(s.lastStatus, 403);
    CHECK_EQ(s.retryInS, 60u);
    CHECK_EQ(countEvents(ylog::EV_SERVER_LOST), 1u);
    CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 0u);
    r.run(61);
    CHECK_EQ(r.srv.count("/api/v1/device/register"), reg + 1);  // registers again, as before
    CHECK(r.cli.status(r.now).registered);
  }
}

TEST(sync_claim_409_429_502_503_answers) {
  // By the status code only: the bodies below (and an empty one) do not change the result.
  struct Case { int status; const char* body; ClaimResult want; bool repeat; };
  const Case cases[] = {
      {409, "{\"error\":\"linked\"}", ClaimResult::Conflict, false},
      {409, "", ClaimResult::Conflict, false},
      {429, "{\"status\":\"limit\"}", ClaimResult::TooMany, true},
      {429, "", ClaimResult::TooMany, true},
      {502, "{\"detail\":\"Bad Gateway\"}", ClaimResult::MailNotSent, true},
      {502, "", ClaimResult::MailNotSent, true},
      {503, "{\"detail\":\"Service Unavailable\"}", ClaimResult::MailNotSetUp, true},
      {503, "{\"status\":\"email_sent\"}", ClaimResult::MailNotSetUp, true},
  };
  for (const Case& c : cases) {
    Rig r;
    runSynced(r, 62);
    size_t reg = r.srv.count("/api/v1/device/register");
    r.srv.claimStatus = c.status;
    r.srv.claimBody = c.body;
    r.cli.requestClaim("owner@example.com");
    r.run(1);
    Status s = r.cli.status(r.now);
    CHECK(s.claimResult == c.want);
    CHECK_EQ(s.lastStatus, c.status);
    CHECK(s.registered && !s.blocked);
    CHECK(s.connected);         // the server answered
    CHECK_EQ(s.retryInS, 0u);   // the register / log / heartbeat pause is not touched
    CHECK_EQ(s.claimRetryInS, c.repeat ? 60u : 0u);
    CHECK_EQ(countEvents(ylog::EV_SERVER_LOST), 0u);
    CHECK_EQ(countEvents(ylog::EV_SERVER_BLOCKED), 0u);
    // The log still goes out while the claim waits.
    r.add(5);
    r.run(59);
    CHECK_EQ(r.log.stats().unsent, 0u);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), 1u);
    r.run(1);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), c.repeat ? 2u : 1u);
    if (c.repeat) {
      CHECK(r.srv.bodies.back() == "{\"email\":\"owner@example.com\"}");
      CHECK_EQ(r.cli.status(r.now).claimRetryInS, 120u);
      r.srv.claimStatus = 0;  // the next repeat is accepted
      r.run(120);
      s = r.cli.status(r.now);
      CHECK(s.claimResult == ClaimResult::Sent);
      CHECK_EQ(s.claimRetryInS, 0u);
      CHECK_EQ(r.srv.count("/api/v1/device/claim"), 3u);
    }
    r.run(3600);
    CHECK_EQ(r.srv.count("/api/v1/device/register"), reg);  // never a new registration
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), c.repeat ? 3u : 1u);  // nothing more after the final answer
  }
}

// The present server answers a claim with {"status":"email_sent"} only: email_masked and sent_at are optional.
TEST(sync_claim_200_with_status_only) {
  Rig r;
  runSynced(r, 62);
  r.srv.claimStatus = 200;
  r.srv.claimBody = "{\"status\":\"email_sent\"}";
  r.cli.requestClaim("owner@example.com");
  LinkInput in = r.good();
  r.run(1);
  in.utc = 1700000000u + (uint32_t)(r.now / 1000);
  r.dev().pendingEmail = "owner@example.com";  // the server knows the e-mail went out: heartbeats say claim_pending
  Status s = r.cli.status(r.now);
  CHECK(s.claimResult == ClaimResult::Sent);
  CHECK(s.claim == Claim::Pending);
  CHECK(!strcmp(s.email, "o***@example.com"));      // masked on the board
  CHECK(!strcmp(s.sentTo, "owner@example.com"));    // as typed, for the page
  CHECK_EQ(s.claimSentAt, in.utc);                 // the board's own time
  CHECK(s.connected && s.lastStatus == 200);
  CHECK_EQ(s.claimRetryInS, 0u);
  CHECK_EQ(s.retryInS, 0u);
  CHECK_EQ(countEvents(ylog::EV_SERVER_LOST), 0u);
  size_t hb = r.srv.count("/api/v1/device/heartbeat");
  r.run(1);
  CHECK_EQ(r.srv.count("/api/v1/device/heartbeat"), hb + 1);  // a heartbeat at once after the claim
  r.run(3600);
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), 1u);          // no repeat
  // Kept over a restart: the masked address and the time.
  r.cli = SyncClient();
  r.begin();
  s = r.cli.status(r.now);
  CHECK(s.claim == Claim::Pending);
  CHECK(!strcmp(s.email, "o***@example.com"));
  CHECK_EQ(s.claimSentAt, in.utc);
  // 200 without "email_sent" is not a success.
  Rig r2;
  runSynced(r2, 62);
  r2.srv.claimStatus = 200;
  r2.srv.claimBody = "{}";
  r2.cli.requestClaim("owner@example.com");
  r2.run(1);
  CHECK(r2.cli.status(r2.now).claimResult == ClaimResult::Failed);
  CHECK(r2.cli.status(r2.now).claim == Claim::None);
}

// Claim with no answer at all (network error -1, timeout while reading -4): repeated on the claim schedule like
// 429 / 502 / 503; the connection counts as lost (event) and the shared pause starts as for any request.
TEST(sync_claim_no_answer_repeats) {
  const int errs[] = {-1, -4};
  for (int e : errs) {
    Rig r;
    runSynced(r, 62);
    size_t reg = r.srv.count("/api/v1/device/register");
    r.srv.claimStatus = e;  // only the claim gets no answer
    r.cli.requestClaim("owner@example.com");
    r.run(1);
    Status s = r.cli.status(r.now);
    CHECK(s.claimResult == ClaimResult::NoServer);
    CHECK_EQ(s.lastStatus, e);
    CHECK(!s.connected);
    CHECK_EQ(countEvents(ylog::EV_SERVER_LOST), 1u);
    CHECK_EQ(s.claimRetryInS, 60u);
    CHECK_EQ(s.retryInS, 60u);  // the shared pause, as for any request without an answer
    r.run(59);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), 1u);
    r.run(1);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), 2u);
    CHECK(r.srv.bodies.back() == "{\"email\":\"owner@example.com\"}");
    CHECK_EQ(r.cli.status(r.now).claimRetryInS, 120u);
    r.srv.claimStatus = 0;  // the network is back
    r.run(120);
    s = r.cli.status(r.now);
    CHECK(s.claimResult == ClaimResult::Sent);
    CHECK(s.connected);
    CHECK_EQ(s.claimRetryInS, 0u);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), 3u);
    r.run(3600);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), 3u);
    CHECK_EQ(r.srv.count("/api/v1/device/register"), reg);
  }
}

// The whole server unreachable: the claim keeps its own schedule (not the shared pause) and goes out when it is back.
TEST(sync_claim_repeats_while_server_down) {
  Rig r;
  runSynced(r, 62);
  r.srv.down = -1;
  r.cli.requestClaim("owner@example.com");
  r.run(1);
  CHECK(r.cli.status(r.now).claimResult == ClaimResult::NoServer);
  r.run(60);
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), 2u);
  CHECK(r.cli.status(r.now).claimResult == ClaimResult::NoServer);
  r.srv.down = 0;
  r.run(120);
  CHECK_EQ(r.srv.count("/api/v1/device/claim"), 3u);
  CHECK(r.cli.status(r.now).claimResult == ClaimResult::Sent);
}

// One schedule for every repeat reason (503, no answer, 502 keep doubling); any other answer ends the repeats:
// 400 / 422 / 403 / 401 / 404 / 500 and a failed register.
TEST(sync_claim_repeat_reasons_share_schedule_and_others_end_it) {
  {
    Rig r;
    runSynced(r, 62);
    r.srv.claimStatus = 503;
    r.cli.requestClaim("owner@example.com");
    r.run(1);
    CHECK_EQ(r.cli.status(r.now).claimRetryInS, 60u);
    r.srv.claimStatus = -1;
    r.run(60);
    CHECK(r.cli.status(r.now).claimResult == ClaimResult::NoServer);
    CHECK_EQ(r.cli.status(r.now).claimRetryInS, 120u);
    r.srv.claimStatus = 502;
    r.run(120);
    CHECK(r.cli.status(r.now).claimResult == ClaimResult::MailNotSent);
    CHECK_EQ(r.cli.status(r.now).claimRetryInS, 240u);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), 3u);
  }
  struct End { int status; const char* body; ClaimResult want; };
  const End ends[] = {
      {400, "", ClaimResult::Invalid},
      {422, "", ClaimResult::Invalid},
      {403, "{\"detail\":\"Limit reached\"}", ClaimResult::Limit},
      {403, "{\"detail\":\"Not available\"}", ClaimResult::Blocked},
      {403, "", ClaimResult::Failed},
      {401, "", ClaimResult::Failed},
      {404, "", ClaimResult::Failed},
      {500, "", ClaimResult::Failed},
  };
  for (const End& c : ends) {
    Rig r;
    runSynced(r, 62);
    r.srv.claimStatus = -1;  // first a repeat is waiting
    r.cli.requestClaim("owner@example.com");
    r.run(1);
    CHECK(r.cli.status(r.now).claimResult == ClaimResult::NoServer);
    r.srv.claimStatus = c.status;
    r.srv.claimBody = c.body;
    r.run(60);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), 2u);
    Status s = r.cli.status(r.now);
    CHECK(s.claimResult == c.want);
    CHECK_EQ(s.claimRetryInS, 0u);
    r.srv.claimStatus = 0;
    r.srv.claimBody.clear();
    r.srv.deny403.clear();
    r.run(4000);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), 2u);  // no repeat after it
  }
  {
    // Pressed while not registered: a failed register ends the claim (as before), without a repeat.
    Rig r;
    r.srv.down = 503;
    r.cli.requestClaim("owner@example.com");
    r.run(1);
    Status s = r.cli.status(r.now);
    CHECK(s.claimResult == ClaimResult::Failed);
    CHECK_EQ(s.claimRetryInS, 0u);
    r.srv.down = 0;
    r.run(4000);
    CHECK_EQ(r.srv.count("/api/v1/device/claim"), 0u);
  }
}

// Claim repeats after 429 / 502 / 503: 1, 2, 4, 8, 16, 30, 30 min after each answer.
TEST(sync_claim_repeat_schedule) {
  Rig r;
  runSynced(r, 62);
  r.srv.claimStatus = 503;
  r.cli.requestClaim("owner@example.com");
  std::vector<uint64_t> at;
  size_t seen = 0;
  for (uint32_t i = 0; i < 2 * 3600 + 3000 && at.size() < 8; ++i) {
    r.run(1);
    size_t n = r.srv.count("/api/v1/device/claim");
    if (n != seen) {
      seen = n;
      at.push_back(r.now);
    }
  }
  CHECK_EQ(at.size(), 8u);
  const uint64_t want[] = {60, 120, 240, 480, 960, 1800, 1800};
  for (size_t i = 0; i + 1 < at.size() && i < 7; ++i) CHECK_EQ((at[i + 1] - at[i]) / 1000, want[i]);
  CHECK(r.cli.status(r.now).claimResult == ClaimResult::MailNotSetUp);
}

// D107: temp_c is T1; without any DS18B20 the SHT31 enclosure temperature goes there.
TEST(sync_temp_c_from_sht_without_ds18b20_d107) {
  SensorSnapshot o;
  pickTemp(0, false, 0, true, 22965, o);  // the second board: SHT31 only
  CHECK(o.hasTemp && o.tempMc == 22965);
  CHECK(sensorsJson(o).find("\"temp_c\":23.0,") != std::string::npos);
  pickTemp(0, false, 0, false, 0, o);  // neither sensor
  CHECK(!o.hasTemp);
  CHECK(sensorsJson(o).find("\"temp_c\":null,") != std::string::npos);
  pickTemp(1, true, 18250, true, 22965, o);  // DS18B20 T1 wins
  CHECK(o.hasTemp && o.tempMc == 18250);
  pickTemp(2, false, 0, true, 22965, o);  // DS18B20 connected, no reading now: null, not the enclosure
  CHECK(!o.hasTemp);
  pickTemp(0, false, 0, true, -5450, o);
  CHECK(sensorsJson(o).find("\"temp_c\":-5.5,") != std::string::npos);
}

// ---------- channels (D108) ----------

namespace {
ChannelsSnapshot g_ch;
void channelsFake(ChannelsSnapshot& o) { o = g_ch; }
bool hasChd(const std::string& b) { return b.find("\"chd\":") != std::string::npos; }
bool hasChv(const std::string& b) { return b.find("\"chv\":") != std::string::npos; }
// 1 INA226 (V1 + pump on its shunt) and the water sensor, as in docs/SERVER_API_CHANNELS.md section 7.
void exampleChannels() {
  g_ch = ChannelsSnapshot();
  g_ch.n = 3;
  ChannelEntry& v = g_ch.e[0];
  v.id = "ina1.v"; v.type = 'v'; v.src = 17; v.decimals = 2;
  v.prio = true; v.hasLo = v.hasHi = true; v.lo = 10800; v.hi = 15000;
  v.valid = true; v.value = 12840;
  ChannelEntry& i = g_ch.e[1];
  i.id = "ina1.i"; i.type = 'i'; i.src = 33; i.decimals = 3; i.shuntUohm = 10000;
  i.prio = true; i.onMa = 1000; i.offMa = 600;
  i.valid = true; i.value = 0;
  ChannelEntry& w = g_ch.e[2];
  w.id = "w1"; w.type = 'w'; w.src = 81;
  w.valid = true; w.value = 0;
}
std::vector<std::string> hbBodies(const FakeServer& s) {
  std::vector<std::string> o;
  for (size_t k = 0; k < s.paths.size(); ++k)
    if (s.paths[k] == "/api/v1/device/heartbeat") o.push_back(s.bodies[k]);
  return o;
}
}  // namespace

TEST(sync_channels_json_d108) {
  exampleChannels();
  std::string arr = chdArray(g_ch, 1);
  CHECK(arr == "[{\"id\":\"ina1.v\",\"t\":\"v\",\"src\":17,\"lo\":10.8,\"hi\":15},"
               "{\"id\":\"ina1.i\",\"t\":\"i\",\"src\":33,\"sh\":10,\"pump\":1,\"on\":1,\"off\":0.6},"
               "{\"id\":\"w1\",\"t\":\"w\",\"src\":81}]");
  std::string rev = chanRev(arr);
  CHECK_EQ(rev.size(), 4u);
  CHECK(rev == chanRev(arr));  // same description, same revision (also after a restart)
  CHECK(chvJson(g_ch, rev, 1) == "{\"r\":\"" + rev + "\",\"v\":[12.84,0.000,\"dry\"]}");
  CHECK(chanRev("123456789") == "29b1");  // CRC-16/CCITT-FALSE check value
  // Missing value, wet, clamp current with 2 decimals, temperature thresholds, shunt 0.5 mOhm, local name.
  g_ch.e[0].valid = false;
  g_ch.e[2].value = 1000;
  g_ch.e[1].shuntUohm = 500;
  std::strcpy(g_ch.e[1].name, "Помпа \"1\"");
  CHECK(chvJson(g_ch, "abcd", 1) == "{\"r\":\"abcd\",\"v\":[null,0.000,\"wet\"]}");
  CHECK(chdArray(g_ch, 1).find("\"sh\":0.5,") != std::string::npos);
  CHECK(chdArray(g_ch, 1).find("\"n\":\"Помпа \\\"1\\\"\"") != std::string::npos);
  ChannelsSnapshot t;
  t.n = 2;
  t.e[0].id = "clamp1.i"; t.e[0].type = 'i'; t.e[0].src = 35; t.e[0].decimals = 2; t.e[0].valid = true; t.e[0].value = 1234;
  t.e[1].id = "t1"; t.e[1].type = 't'; t.e[1].src = 49; t.e[1].decimals = 1; t.e[1].prio = true;
  t.e[1].hasLo = t.e[1].hasHi = true;
  t.e[1].lo = -10000; t.e[1].hi = 60000; t.e[1].valid = true; t.e[1].value = -2450;
  CHECK(chvJson(t, "0000", 1) == "{\"r\":\"0000\",\"v\":[1.23,-2.5]}");
  CHECK(chdArray(t, 1).find("\"lo\":-10,\"hi\":60}") != std::string::npos);
  t.n = 0;
  CHECK(chdArray(t, 1) == "[]");
  // UTF-8 kept, broken sequences and control characters dropped.
  CHECK(jsonUtf8("Насос") == "\"Насос\"");
  CHECK(jsonUtf8("a\xD0\tb\xFF" "c") == "\"abc\"");
  CHECK(jsonUtf8("\xE2\x82") == "\"\"");
}

namespace {
void attachChannels(Rig& r) {
  r.cli = SyncClient();
  Deps dd;
  dd.kv = &r.kv; dd.creds = &r.creds; dd.http = &r.srv; dd.log = &r.src; dd.random = rnd; dd.event = onEvent;
  dd.deviceId = "YM-A1B2C3D4E5F6"; dd.fw = "3.5.12"; dd.channels = channelsFake;
  CHECK(r.cli.begin(dd));
}
}  // namespace

TEST(sync_channels_not_sent_to_an_older_server_d108) {
  exampleChannels();
  Rig r;
  attachChannels(r);
  r.run(62 + 3 * 300);
  auto hb = hbBodies(r.srv);
  CHECK(hb.size() >= 3u);
  for (auto& b : hb) CHECK(!hasChd(b) && !hasChv(b));  // the 3.5.11 heartbeat
  CHECK(!r.cli.serverKnowsChannels());
}

TEST(sync_channels_with_a_server_that_knows_them_d108) {
  exampleChannels();
  Rig r;
  r.srv.chans = true;
  attachChannels(r);
  r.run(62);
  auto hb = hbBodies(r.srv);
  // First heartbeat: the board does not know yet; the answer has ch_rev "" -> the next one at once with both.
  CHECK_EQ(hb.size(), 2u);
  CHECK(!hasChd(hb[0]) && !hasChv(hb[0]));
  CHECK(hasChd(hb[1]) && hasChv(hb[1]));
  std::string rev = chanRev(chdArray(g_ch, 1));
  CHECK(hb[1].find(",\"chd\":{\"v\":1,\"r\":\"" + rev + "\",\"c\":[{\"id\":\"ina1.v\"") != std::string::npos);
  CHECK(hb[1].find(",\"chv\":{\"r\":\"" + rev + "\",\"v\":[12.84,0.000,\"dry\"]}") != std::string::npos);
  CHECK(hb[1].find("\"sensors\":") < hb[1].find("\"chd\":"));  // sensors stays, unchanged
  CHECK(r.srv.chRev == rev && r.cli.serverChannelsRev() == rev);
  // Next heartbeats: values only, at the normal period.
  r.run(2 * 300);
  hb = hbBodies(r.srv);
  CHECK_EQ(hb.size(), 4u);
  CHECK(!hasChd(hb[2]) && hasChv(hb[2]) && !hasChd(hb[3]));
  // A new value changes only chv.
  g_ch.e[0].value = 12900;
  r.run(300);
  hb = hbBodies(r.srv);
  CHECK(!hasChd(hb.back()) && hb.back().find("[12.90,") != std::string::npos);
  // Page saved, description changed: a heartbeat at once with the new description.
  g_ch.e[1].onMa = 1200;
  r.cli.limitsChanged();
  CHECK_EQ(r.run(1), 1u);
  hb = hbBodies(r.srv);
  CHECK(hasChd(hb.back()) && hb.back().find("\"on\":1.2,") != std::string::npos);
  std::string rev2 = chanRev(chdArray(g_ch, 1));
  CHECK(rev2 != rev && r.srv.chRev == rev2);
  // Saved without a change: nothing extra.
  r.cli.limitsChanged();
  CHECK_EQ(r.run(5), 0u);
  // A channel appears (sensor connected): with the next regular heartbeat, not later.
  g_ch.n = 4;
  g_ch.e[3].id = "t1"; g_ch.e[3].type = 't'; g_ch.e[3].src = 49; g_ch.e[3].decimals = 1;
  r.run(300);
  hb = hbBodies(r.srv);
  CHECK(hasChd(hb.back()) && hb.back().find("{\"id\":\"t1\"") != std::string::npos &&
        hb.back().find(",null]}") != std::string::npos);
  // Refresh every 6 hours.
  size_t from = hbBodies(r.srv).size();
  r.run(6 * 3600 + 300);
  hb = hbBodies(r.srv);
  size_t with = 0;
  for (size_t k = from; k < hb.size(); ++k) with += hasChd(hb[k]);
  CHECK_EQ(with, 1u);
  // The server lost the description (other ch_rev): sent again at once.
  r.srv.chRev = "dead";
  size_t n = hbBodies(r.srv).size();
  r.run(300);  // the regular heartbeat (values only) reveals it; the next one follows at once
  hb = hbBodies(r.srv);
  CHECK_EQ(hb.size(), n + 2);
  CHECK(!hasChd(hb[n]) && hasChd(hb[n + 1]));
  CHECK(r.srv.chRev == chanRev(chdArray(g_ch, 1)));
  // Restart: the first accepted heartbeat after the server's answer carries it again.
  attachChannels(r);
  size_t before = hbBodies(r.srv).size();
  r.run(62);
  hb = hbBodies(r.srv);
  CHECK(hb.size() >= before + 2);
  CHECK(!hasChd(hb[before]) && hasChd(hb[before + 1]));
}

TEST(sync_channels_server_that_does_not_store_is_not_flooded_d108) {
  exampleChannels();
  Rig r;
  r.srv.chans = true;
  r.srv.chStore = false;  // answers ch_rev "" forever
  attachChannels(r);
  r.run(62 + 3 * 300);
  auto hb = hbBodies(r.srv);
  CHECK(hb.size() <= 6u);  // 2 at start, then the 5-minute period
  for (size_t k = 1; k < hb.size(); ++k) CHECK(hasChd(hb[k]));  // offered again in every heartbeat
  // The server drops channels support (rolled back): back to the 3.5.11 heartbeat.
  r.srv.chans = false;
  r.run(2 * 300);
  hb = hbBodies(r.srv);
  CHECK(hasChd(hb[hb.size() - 2]) || hasChv(hb[hb.size() - 2]));  // sent before the answer told
  CHECK(!hasChd(hb.back()) && !hasChv(hb.back()));
}

// ---------- channels v2 (D111, docs/SERVER_API_CHANNELS_V2_DRAFT.md sections 3, 6, 9) ----------

namespace {
// Example 11.1 as the board fills it (names, words, Priority, out-of-norm bits) with lh 1207.
void exampleV2() {
  g_ch = ChannelsSnapshot();
  g_ch.n = 3;
  g_ch.lh = 1207;
  ChannelEntry& v = g_ch.e[0];
  v.id = "ina1.v"; v.type = 'v'; v.src = 17; v.decimals = 2; v.prio = true;
  v.hasLo = v.hasHi = true; v.lo = 11800; v.hi = 15000;
  std::strcpy(v.name, "Аккумулятор");
  v.words.n = 3; v.words.b[0] = 11800; v.words.b[1] = 12200;
  std::strcpy(v.words.t[0], "Разряжен"); std::strcpy(v.words.t[1], "Внимание"); std::strcpy(v.words.t[2], "Норма");
  v.valid = true; v.value = 11620; v.out = true;
  ChannelEntry& i = g_ch.e[1];
  i.id = "ina1.i"; i.type = 'i'; i.src = 33; i.decimals = 3; i.shuntUohm = 10000; i.prio = true;
  i.hasHi = true; i.hi = 8000; i.onMa = 1000; i.offMa = 600;
  std::strcpy(i.name, "Трюмная помпа");
  i.valid = true; i.value = 0;
  ChannelEntry& w = g_ch.e[2];
  w.id = "w1"; w.type = 'w'; w.src = 81; w.prio = true;
  std::strcpy(w.name, "Трюм");
  w.words.n = 2; std::strcpy(w.words.t[0], "Сухо"); std::strcpy(w.words.t[1], "Вода!");
  w.valid = true; w.value = 0;
}
void sensorsV2(SensorSnapshot& o) { o.hasVoltage = true; o.voltageMv = 11620; }
void limitsV2(LimitsSnapshot& o) { o.hasVolt = true; o.vLowMv = 11800; o.vHighMv = 15000; }
void attachV2(Rig& r) {
  r.cli = SyncClient();
  Deps dd;
  dd.kv = &r.kv; dd.creds = &r.creds; dd.http = &r.srv; dd.log = &r.src; dd.random = rnd; dd.event = onEvent;
  dd.deviceId = "YM-A1B2C3D4E5F6"; dd.fw = "3.6.0"; dd.channels = channelsFake;
  dd.sensors = sensorsV2; dd.limits = limitsV2;
  CHECK(r.cli.begin(dd));
}
bool has(const std::string& b, const char* what) { return b.find(what) != std::string::npos; }
}  // namespace

TEST(sync_channels_v2_after_ch_v_2_no_sensors_no_limits_with_lh_d111) {
  exampleV2();
  Rig r;
  r.srv.chans = r.srv.chV2 = true;
  attachV2(r);
  r.run(62);
  auto hb = hbBodies(r.srv);
  // First heartbeat as 3.5.11 (the board does not know the server yet); the answer has ch_rev and ch_v 2: the next
  // one at once in v2.
  CHECK_EQ(hb.size(), 2u);
  CHECK(has(hb[0], "\"sensors\":") && has(hb[0], "\"limits\":") && !hasChd(hb[0]) && !has(hb[0], "\"lh\":"));
  CHECK(!has(hb[1], "\"sensors\":") && !has(hb[1], "\"limits\":"));
  CHECK(has(hb[1], ",\"lh\":1207,\"chd\":{\"v\":2,\"r\":\"38c4\",\"c\":[{\"id\":\"ina1.v\""));
  CHECK(has(hb[1], ",\"chv\":{\"r\":\"38c4\",\"v\":[11.62,0.000,\"dry\"],\"o\":1}"));
  CHECK(r.srv.chRev == "38c4");
  CHECK_EQ(r.cli.channelsVersion(), 2);
  CHECK_EQ(r.cli.status(r.now).channelsV, 2);
  // Values only afterwards, still without sensors / limits; lh follows the log.
  g_ch.lh = 1300;
  g_ch.e[0].out = false;
  g_ch.e[2].value = 1000;
  g_ch.e[2].out = true;
  r.run(300);
  hb = hbBodies(r.srv);
  CHECK_EQ(hb.size(), 3u);
  CHECK(!hasChd(hb[2]) && !has(hb[2], "\"sensors\":") && !has(hb[2], "\"limits\":"));
  CHECK(has(hb[2], ",\"lh\":1300,\"chv\":{\"r\":\"38c4\",\"v\":[11.62,0.000,\"wet\"],\"o\":4}"));
  // Page saved (a word changed): the description at once; limitsChanged does not bring "limits" back.
  std::strcpy(g_ch.e[0].words.t[2], "Хорошо");
  r.cli.limitsChanged();
  CHECK_EQ(r.run(1), 1u);
  hb = hbBodies(r.srv);
  CHECK(hasChd(hb.back()) && has(hb.back(), "\"Хорошо\"") && !has(hb.back(), "\"limits\":"));
  CHECK(r.srv.chRev != "38c4");
}

TEST(sync_channels_v2_server_without_ch_v_gets_v1_and_limits_again_d111) {
  exampleV2();
  Rig r;
  r.srv.chans = r.srv.chV2 = true;
  attachV2(r);
  r.run(62 + 300);
  // The server drops v2 (answers ch_rev only, D108): the next heartbeat is v1 at once, with sensors and limits
  // ("limits" as the first after start), no lh, no "o".
  r.srv.chV2 = false;
  size_t n = hbBodies(r.srv).size();
  r.run(310);
  auto hb = hbBodies(r.srv);
  CHECK_EQ(hb.size(), n + 2);
  CHECK(has(hb[n], "\"lh\":"));  // sent in v2 before the answer told
  const std::string& b = hb[n + 1];
  CHECK(has(b, "\"sensors\":") && has(b, "\"limits\":") && !has(b, "\"lh\":"));
  CHECK(has(b, ",\"chd\":{\"v\":1,\"r\":\"0d80\",\"c\":[{\"id\":\"ina1.v\",\"t\":\"v\",\"src\":17,\"lo\":11.8,\"hi\":15,"));
  CHECK(has(b, ",\"chv\":{\"r\":\"0d80\",\"v\":[11.62,0.000,\"dry\"]}"));
  CHECK_EQ(r.cli.channelsVersion(), 1);
  // And back to v2: chd v2 at once, without sensors / limits.
  r.srv.chV2 = true;
  n = hbBodies(r.srv).size();
  r.run(300);
  hb = hbBodies(r.srv);
  CHECK_EQ(hb.size(), n + 2);
  CHECK(has(hb[n + 1], "\"chd\":{\"v\":2,\"r\":\"38c4\"") && !has(hb[n + 1], "\"sensors\":"));
  // A server without channels at all: the 3.5.11 heartbeat.
  r.srv.chans = false;
  r.run(2 * 300);
  hb = hbBodies(r.srv);
  CHECK(!hasChd(hb.back()) && !hasChv(hb.back()) && !has(hb.back(), "\"lh\":") && has(hb.back(), "\"sensors\":"));
  CHECK_EQ(r.cli.channelsVersion(), 0);
}

// D114: the device key is made only when there is none; a key that cannot be read or is damaged is never replaced,
// and the client then sends nothing in this run.
namespace {
struct KeyRig {
  MemKvStore kv, secKv;
  MemSegStore seg{64 * 1024 * 4};
  ycred::CredStore creds{secKv};
  EventLog log{seg, kv};
  EventLogSource src{log};
  FakeServer srv;
  SyncClient cli;
  bool start() {
    ylog::LogConfig c;
    c.deviceId = 1;
    c.bootId = 1;
    c.random32 = rnd32;
    c.clock = stampNow;
    log.begin(c);
    Deps d;
    d.kv = &kv;
    d.creds = &creds;
    d.http = &srv;
    d.log = &src;
    d.random = rnd;
    d.event = onEvent;
    d.deviceId = "YM-A1B2C3D4E5F6";
    d.fw = "3.6.2";
    return cli.begin(d);
  }
  std::vector<uint8_t> token() {
    auto it = secKv.items.find("ym-cred/srv_token");
    return it == secKv.items.end() ? std::vector<uint8_t>() : it->second.bytes;
  }
};
const char* kKey64 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";  // test value  gitleaks:allow
}  // namespace

TEST(sync_key_only_made_when_absent) {
  {  // first start: no key, secrets writable -> made and saved
    KeyRig r;
    r.creds.begin();
    CHECK(r.start());
    CHECK(r.cli.keyState() == SyncClient::KeyState::Created);
    CHECK_EQ(r.token().size(), kKeyHexLen + 1);
  }
  {  // a key from before: kept as it is
    KeyRig r;
    r.creds.begin();
    CHECK(r.creds.set(ycred::CRED_SERVER_TOKEN, kKey64));
    CHECK(r.start());
    CHECK(r.cli.keyState() == SyncClient::KeyState::Ok);
    char k[80];
    CHECK(r.creds.get(ycred::CRED_SERVER_TOKEN, k, sizeof(k)) && !strcmp(k, kKey64));
  }
}

TEST(sync_key_never_replaced_when_unreadable_or_damaged) {
  {  // the secrets store cannot be read (nvs_sec unusable)
    KeyRig r;
    r.creds.begin();
    CHECK(r.creds.set(ycred::CRED_SERVER_TOKEN, kKey64));
    std::vector<uint8_t> before = r.token();
    r.secKv.failGets = true;
    CHECK(!r.start());
    CHECK(r.cli.keyState() == SyncClient::KeyState::Unreadable);
    r.secKv.failGets = false;
    CHECK(r.token() == before);  // not overwritten
    CHECK(r.srv.paths.empty());
  }
  {  // secrets written by a newer firmware: not read, not replaced, nothing written
    KeyRig r;
    r.secKv.setU16("ym-cred", "schema", ycred::kCurrentSchema + 1);
    r.secKv.setStr("ym-cred", "srv_token", kKey64);
    int writes = (int)r.secKv.writes.size();
    CHECK(r.creds.begin() == ycred::State::Newer);
    CHECK(!r.start());
    CHECK(r.cli.keyState() == SyncClient::KeyState::Unreadable);
    CHECK_EQ((int)r.secKv.writes.size(), writes);
  }
  {  // newer schema and no key at all: still nothing is made
    KeyRig r;
    r.secKv.setU16("ym-cred", "schema", ycred::kCurrentSchema + 1);
    r.creds.begin();
    CHECK(!r.start());
    CHECK(r.token().empty());
  }
  {  // a damaged key (not 64 hex digits) stays: replacing it would also lose the binding
    KeyRig r;
    r.creds.begin();
    CHECK(r.creds.set(ycred::CRED_SERVER_TOKEN, "not-a-key"));
    CHECK(!r.start());
    CHECK(r.cli.keyState() == SyncClient::KeyState::Malformed);
    char k[80];
    CHECK(r.creds.get(ycred::CRED_SERVER_TOKEN, k, sizeof(k)) && !strcmp(k, "not-a-key"));
  }
  {  // no key, but it cannot be saved: not used (would change at every start)
    KeyRig r;
    r.creds.begin();
    r.secKv.failSetsAfter = 0;
    CHECK(!r.start());
    CHECK(r.cli.keyState() == SyncClient::KeyState::NotSaved);
  }
}

// D114: a board without Wi-Fi, without internet, with sync off, without a server or without a usable key is idle,
// not stuck: t_sync (app/cloud.cpp taskFn) marks at the top of every pass, and every pass in these states is short.
// Model of the loop on the real SyncClient: each pass = mark, 1 s pause, then the work of the state; a pass that
// sends a request costs a pessimistic 60 s (3 x 20 s HTTPS timeouts). The supervisor checks at the end of each
// pass, when the gap since the mark is longest. 6 hours per state: no restart.
namespace {
size_t superviseSync(Rig& r, uint32_t hours, bool syncOn, bool ready, LinkInput in, uint64_t* longestGap) {
  size_t restarts = 0;
  uint64_t mark = 0;
  *longestGap = 0;
  uint64_t end = r.now + (uint64_t)hours * 3600 * 1000;
  while (r.now < end) {
    mark = r.now;  // markAlive()
    r.now += 1000;  // vTaskDelay(1000)
    if (ready && syncOn) {
      in.utc = 1700000000u + (uint32_t)(r.now / 1000);
      if (r.cli.tick(r.now, in) != Op::None) r.now += 60000;
    }
    *longestGap = std::max(*longestGap, r.now - mark);
    if (yhealth::syncStalled(r.now, mark, false)) ++restarts;
  }
  return restarts;
}
}  // namespace

TEST(sync_watch_idle_states_are_not_a_stall) {
  uint64_t gap = 0;
  {  // no Wi-Fi at all
    Rig r;
    LinkInput in = r.good();
    in.staConnected = false;
    in.internet = false;
    in.rssi = 0;
    CHECK_EQ(superviseSync(r, 6, true, true, in, &gap), (size_t)0);
    CHECK(gap <= 61000);
  }
  {  // Wi-Fi without internet (DNS fails)
    Rig r;
    LinkInput in = r.good();
    in.internet = false;
    CHECK_EQ(superviseSync(r, 6, true, true, in, &gap), (size_t)0);
  }
  {  // sync switched off on the Cloud screen: no requests, the loop only marks
    Rig r;
    size_t before = r.srv.paths.size();
    CHECK_EQ(superviseSync(r, 6, false, true, r.good(), &gap), (size_t)0);
    CHECK_EQ(r.srv.paths.size(), before);
    CHECK_EQ(gap, (uint64_t)1000);
  }
  {  // server unreachable (no connection), then answering 503: retries with back-off, every pass short
    Rig r;
    r.srv.down = -1;
    CHECK_EQ(superviseSync(r, 6, true, true, r.good(), &gap), (size_t)0);
    CHECK(r.srv.paths.size() > 0);
    CHECK(gap <= 61000);
    r.srv.down = 503;
    CHECK_EQ(superviseSync(r, 6, true, true, r.good(), &gap), (size_t)0);
  }
  {  // no usable key (client not ready): the loop only marks
    Rig r;
    CHECK_EQ(superviseSync(r, 6, true, false, r.good(), &gap), (size_t)0);
  }
  // And a real stall is still caught: one pass that never ends.
  CHECK(yhealth::syncStalled(1000 + yhealth::kSyncStallMs, 1000, false));
}
