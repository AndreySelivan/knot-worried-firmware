// docs/TEST_VECTORS.json: five log records made by the firmware's own log code (EventLog + packRecord).
// The test checks the file against the code; YM_WRITE_VECTORS=1 tests/host/run.sh vectors rewrites it.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "core/event_log.h"
#include "core/log_query.h"
#include "mem_kv_store.h"
#include "mem_seg_store.h"
#include "test.h"

using namespace ylog;

namespace {

const uint16_t kBoot = 7;
const uint32_t kUtc = 1762862400;  // 2025-11-11T12:00:00Z
uint32_t vrnd() { return 0x12345678; }
Stamp vclock() { return Stamp{kUtc, 2, 120}; }

std::string hex(const uint8_t* p, size_t n) {
  std::string s;
  char b[3];
  for (size_t i = 0; i < n; ++i) {
    snprintf(b, sizeof(b), "%02x", p[i]);
    s += b;
  }
  return s;
}

struct Vec {
  const char* name;
  const char* typeName;
  LogEventInput ev;
  Stamp when;
  std::string decoded;  // JSON object of the data fields
  LogRecord rec = {};
  uint8_t raw[kRecordSize] = {};
};

std::vector<Vec> build() {
  MemKvStore kv;
  MemSegStore seg(64 * 1024 * 10);
  EventLog log(seg, kv);
  LogConfig c;
  c.deviceId = 0x9FD9EB64;
  c.bootId = kBoot;
  c.random32 = vrnd;
  c.clock = vclock;
  log.begin(c);
  std::vector<Vec> v = {
      {"value_utc0", "VALUE",
       LogEventInput::make(EV_VALUE, SEV_INFO, SRC_VOLT).measurement(12610, MET_VOLTAGE, UNIT_V).flag(LF_REFERENCE),
       Stamp{0, 0, 5}, "{\"value_milli\":12610,\"metric\":1,\"unit\":1,\"meaning\":\"V1 = 12.610 V, reference record, written before the time was known\"}", {}, {}},
      {"time_anchor", "TIME_ANCHOR", LogEventInput::make(EV_TIME_ANCHOR).value((int32_t)(kUtc - 120)),
       Stamp{kUtc, 2, 120}, "{\"utc_minus_uptime\":" + std::to_string(kUtc - 120) + "}"},
      {"value_voltage", "VALUE",
       LogEventInput::make(EV_VALUE, SEV_INFO, SRC_VOLT).measurement(12480, MET_VOLTAGE, UNIT_V),
       Stamp{kUtc + 60, 2, 180}, "{\"value_milli\":12480,\"metric\":1,\"unit\":1,\"meaning\":\"V1 = 12.480 V\"}", {}, {}},
      {"pump_on", "PUMP_ON",
       LogEventInput::make(EV_PUMP_ON, SEV_INFO, SRC_CURRENT).measurement(7480, MET_CURRENT, UNIT_A),
       Stamp{kUtc + 300, 2, 420}, "{\"value_milli\":7480,\"metric\":2,\"unit\":2,\"meaning\":\"pump 1 started at 7.480 A\"}", {}, {}},
      {"pump_off", "PUMP_OFF", LogEventInput::make(EV_PUMP_OFF, SEV_INFO, SRC_CURRENT).pumpOff(30, 812),
       Stamp{kUtc + 330, 2, 450}, "{\"duration_s\":30,\"peak_current_ca\":812,\"meaning\":\"pump 1 ran 30 s, peak 8.12 A\"}", {}, {}},
  };
  std::vector<uint32_t> seqs;
  for (auto& x : v) seqs.push_back(log.append(x.ev, x.when));
  log.flush();
  for (size_t i = 0; i < v.size(); ++i) {
    struct C {
      uint32_t seq;
      LogRecord* out;
    } cx{seqs[i], &v[i].rec};
    log.forEach(seqs[i], [](const LogRecord& r, void* p) {
      C& c = *static_cast<C*>(p);
      if (r.seq == c.seq) *c.out = r;
      return false;
    }, &cx);
    packRecord(v[i].rec, v[i].raw);
  }
  return v;
}

std::string json(const std::vector<Vec>& v) {
  uint8_t check[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  char b[16];
  std::ostringstream o;
  snprintf(b, sizeof(b), "0x%04X", crc16(check, sizeof(check)));
  o << "{\n  \"format\": \"yacht-monitor log record test vectors\",\n  \"version\": 1,\n"
    << "  \"generated_by\": \"tests/host/test_vectors.cpp (firmware EventLog + packRecord)\",\n"
    << "  \"crc16\": {\"name\": \"CRC-16/CCITT-FALSE\", \"poly\": \"0x1021\", \"init\": \"0xFFFF\", \"refin\": false, "
       "\"refout\": false, \"xorout\": \"0x0000\", \"over\": \"bytes 0..29\", \"stored\": \"bytes 30..31, little-endian\", "
       "\"check_123456789\": \""
    << b << "\"},\n"
    << "  \"time_restore\": \"a record with utc = 0 gets utc = A + uptime_s, where A is the u32 in data[0..3] of the first "
       "TIME_ANCHOR record with the same boot_id\",\n"
    << "  \"records\": [\n";
  AnchorIndex anchors;
  for (auto& x : v)
    if (x.rec.type == EV_TIME_ANCHOR) anchors.add(x.rec.bootId, getU32(x.rec.data), x.rec.timeTrust());
  for (size_t i = 0; i < v.size(); ++i) {
    const LogRecord& r = v[i].rec;
    snprintf(b, sizeof(b), "0x%04X", getU16(v[i].raw + 30));
    std::string crc = b;
    snprintf(b, sizeof(b), "0x%02X", r.flags);
    std::string flags = b;
    snprintf(b, sizeof(b), "0x%02X", (unsigned)r.source);
    o << "    {\n      \"name\": \"" << v[i].name << "\",\n      \"hex\": \"" << hex(v[i].raw, kRecordSize) << "\",\n"
      << "      \"fields\": {\"magic\": \"0x4C59\", \"version\": " << (int)r.version << ", \"type\": " << (int)r.type
      << ", \"type_name\": \"" << v[i].typeName << "\", \"seq\": " << r.seq << ", \"utc\": " << r.utc
      << ", \"uptime_s\": " << r.uptimeS << ", \"boot_id\": " << r.bootId << ", \"flags\": \"" << flags
      << "\", \"time_trust\": " << (int)r.timeTrust() << ", \"severity\": " << (int)r.severity << ", \"source\": \""
      << b << "\", \"data_hex\": \"" << hex(r.data, 6) << "\", \"crc16\": \"" << crc << "\"},\n"
      << "      \"data\": " << v[i].decoded;
    if (!r.utc) o << ",\n      \"restored_utc\": " << recordTime(r, anchors).utc;
    o << "\n    }" << (i + 1 < v.size() ? "," : "") << "\n";
  }
  o << "  ]\n}\n";
  return o.str();
}

std::string docsPath() {
  std::string f = __FILE__;  // .../tests/host/test_vectors.cpp
  return f.substr(0, f.rfind("tests/host/")) + "docs/TEST_VECTORS.json";
}

}  // namespace

TEST(vectors_match_docs) {
  std::vector<Vec> v = build();
  CHECK_EQ(v.size(), 5u);
  for (auto& x : v) {
    LogRecord back;
    CHECK(unpackRecord(x.raw, back) == Unpack::Ok);
    CHECK_EQ(back.seq, x.rec.seq);
  }
  CHECK_EQ(v[0].rec.utc, 0u);
  uint8_t check[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  CHECK_EQ(crc16(check, sizeof(check)), 0x29B1);
  std::string want = json(v);
  if (getenv("YM_WRITE_VECTORS")) {
    std::ofstream(docsPath()) << want;
    std::printf("  wrote %s\n", docsPath().c_str());
  }
  std::ifstream in(docsPath());
  std::stringstream have;
  have << in.rdbuf();
  CHECK(have.str() == want);
}
