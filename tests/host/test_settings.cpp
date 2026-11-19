#include <cstring>

#include "core/settings.h"
#include "mem_kv_store.h"
#include "test.h"

using namespace ysettings;

TEST(settings_fresh_writes_schema_and_uses_defaults) {
  MemKvStore kv;
  Settings s(kv);
  CHECK(s.begin() == SchemaState::Fresh);
  uint16_t schema = 0;
  CHECK(kv.getU16("ym-sys", "schema", schema));
  CHECK_EQ(schema, kCurrentSchema);
  CHECK_EQ(s.getNum(Key::ApIdleMin), 15);
  CHECK_EQ(s.getNum(Key::LogProfile), 0);
  CHECK_EQ(s.getNum(Key::RtcProbeS), 300);
  CHECK_EQ(s.getNum(Key::WifiLast), 255);
  char buf[32];
  CHECK(s.getStr(Key::NtpServer, buf, sizeof(buf)));
  CHECK(std::strcmp(buf, "pool.ntp.org") == 0);
  CHECK(s.getStr(Key::ServerUrl, buf, sizeof(buf)));
  CHECK(buf[0] == 0);
  // Only the schema is written on a fresh start: defaults are implicit.
  CHECK_EQ((int)kv.items.size(), 1);
}

TEST(settings_second_boot_is_current) {
  MemKvStore kv;
  { Settings s(kv); s.begin(); }
  Settings s(kv);
  CHECK(s.begin() == SchemaState::Current);
}

TEST(settings_typed_roundtrip_and_native_types) {
  MemKvStore kv;
  Settings s(kv);
  s.begin();
  CHECK(s.setNum(Key::RtcProbeS, 600));
  CHECK_EQ(s.getNum(Key::RtcProbeS), 600);
  CHECK(kv.items["ym-time/probe_s"].type == ykv::Type::U16);
  CHECK(s.setNum(Key::BootCount, 120000));
  CHECK_EQ(s.getU32(Key::BootCount), 120000u);
  CHECK(kv.items["ym-sys/boot_cnt"].type == ykv::Type::U32);
  uint8_t blob[3] = {1, 2, 3}, back[8];
  size_t n = sizeof(back);
  CHECK(!s.getBlob(Key::SensorCfg, back, n));
  CHECK(s.setBlob(Key::SensorCfg, blob, sizeof(blob)));
  n = sizeof(back);
  CHECK(s.getBlob(Key::SensorCfg, back, n) && n == 3 && back[2] == 3);
  CHECK(!s.setBlob(Key::ServerUrl, blob, 3));  // not a blob key
  CHECK(s.setStr(Key::ServerUrl, "https://example.invalid"));
  char buf[64];
  CHECK(s.getStr(Key::ServerUrl, buf, sizeof(buf)));
  CHECK(std::strcmp(buf, "https://example.invalid") == 0);
  char small[8];
  CHECK(!s.getStr(Key::ServerUrl, small, sizeof(small)));  // does not fit
  CHECK(small[0] == 0);
  CHECK(s.erase(Key::ServerUrl));
  CHECK(s.getStr(Key::ServerUrl, buf, sizeof(buf)) && buf[0] == 0);
}

TEST(settings_all_key_names_fit_nvs_limits) {
  for (size_t i = 0; i < (size_t)Key::Count_; ++i) {
    const KeyDef& d = keyDef((Key)i);
    CHECK(std::strlen(d.ns) <= ykv::kMaxNameLen);
    CHECK(std::strlen(d.key) <= ykv::kMaxNameLen);
  }
}

TEST(settings_boot_count_increments_and_persists) {
  MemKvStore kv;
  {
    Settings s(kv);
    s.begin();
    CHECK_EQ(s.incrementBootCount(), 1u);
    CHECK_EQ(s.incrementBootCount(), 2u);
  }
  Settings s(kv);
  s.begin();
  CHECK_EQ(s.incrementBootCount(), 3u);
}

TEST(settings_wifi_slot_roundtrip_48_bytes) {
  MemKvStore kv;
  Settings s(kv);
  s.begin();
  WifiSlot w;
  w.flags = WifiSlot::kEnabled | WifiSlot::kPasswordSet;
  w.priority = 3;
  w.lastRssi = -61;
  w.lastOkUtc = 0x6A000001u;
  std::strcpy(w.ssid, "Marina-Guest-5G-with-a-long-name");  // 32 chars
  const uint8_t bssid[6] = {1, 2, 3, 4, 5, 6};
  std::memcpy(w.bssid, bssid, 6);
  CHECK(s.setWifiSlot(19, w));
  CHECK_EQ(kv.items["ym-wifi/w19"].bytes.size(), (size_t)48);
  CHECK_EQ(kv.items["ym-wifi/w19"].bytes[0], 1);  // format version
  WifiSlot r;
  CHECK(s.getWifiSlot(19, r));
  CHECK_EQ(r.flags, w.flags);
  CHECK_EQ(r.priority, 3);
  CHECK_EQ(r.lastRssi, -61);
  CHECK_EQ(r.lastOkUtc, 0x6A000001u);
  CHECK(std::strcmp(r.ssid, w.ssid) == 0);
  CHECK(std::memcmp(r.bssid, bssid, 6) == 0);
  CHECK(!s.setWifiSlot(20, w));  // out of range
  CHECK(!s.getWifiSlot(0, r));   // empty
}

TEST(settings_wifi_slot_unknown_version_is_ignored) {
  MemKvStore kv;
  Settings s(kv);
  s.begin();
  WifiSlot w;
  std::strcpy(w.ssid, "Boat");
  s.setWifiSlot(0, w);
  kv.items["ym-wifi/w00"].bytes[0] = 2;  // future format
  WifiSlot r;
  CHECK(!s.getWifiSlot(0, r));
}

TEST(settings_factory_reset_scope) {
  MemKvStore kv;
  Settings s(kv);
  s.begin();
  s.incrementBootCount();
  s.setStr(Key::NtpServer, "time.example");
  s.setStr(Key::ServerUrl, "https://srv");
  s.setNum(Key::SyncOn, 0);
  s.setNum(Key::ApIdleMin, 5);
  s.setNum(Key::LogProfile, 0);
  WifiSlot w;
  std::strcpy(w.ssid, "Home");
  s.setWifiSlot(0, w);
  s.setNum(Key::WifiCount, 1);
  kv.setU32("ym-log", "sent_seq", 77);  // owned by event_log, not touched here

  CHECK(s.factoryReset());
  WifiSlot r;
  CHECK(!s.getWifiSlot(0, r));
  CHECK_EQ(s.getNum(Key::WifiCount), 0);
  CHECK_EQ(s.getNum(Key::ApIdleMin), 15);
  CHECK_EQ(s.getNum(Key::SyncOn), 1);  // back to the default: on (D72)
  CHECK(!kv.has("ym-net", "srv_url"));
  // Kept:
  CHECK_EQ(s.getNum(Key::BootCount), 1);
  CHECK_EQ(s.getNum(Key::LogProfile), 0);
  char name[16];
  CHECK(s.getStr(Key::NtpServer, name, sizeof(name)) && std::strcmp(name, "time.example") == 0);
  CHECK(kv.has("ym-log", "sent_seq"));
  CHECK(kv.has("ym-sys", "schema"));
}

// ---- migrations, with a test-only schema chain 1 -> 2 -> 3 ----

static int g_step1 = 0, g_step2 = 0;
static bool g_step2Fails = false;

static bool step1to2(ykv::KvStore& kv) {  // rename ym-sys/boots (u16, thousands) -> boot_cnt
  ++g_step1;
  uint16_t k;
  if (kv.getU16("ym-sys", "boots", k)) {
    if (!kv.setU32("ym-sys", "boot_cnt", (uint32_t)k * 1000)) return false;
    kv.erase("ym-sys", "boots");
  }
  return true;
}
static bool step2to3(ykv::KvStore& kv) {  // add a key
  ++g_step2;
  if (g_step2Fails) return false;
  return kv.setU16("ym-time", "probe_s", 77);
}
static const Migration kChain[] = {{2, step2to3}, {1, step1to2}};  // order in table does not matter

TEST(settings_migration_chain_runs_in_order_and_writes_schema_last) {
  g_step1 = g_step2 = 0;
  g_step2Fails = false;
  MemKvStore kv;
  kv.setU16("ym-sys", "schema", 1);
  kv.setU16("ym-sys", "boots", 45);
  kv.writes.clear();

  Settings s(kv, kChain, 2, 3);
  CHECK(s.begin() == SchemaState::Migrated);
  CHECK_EQ(g_step1, 1);
  CHECK_EQ(g_step2, 1);
  CHECK_EQ(s.getU32(Key::BootCount), 45000u);
  CHECK(!kv.has("ym-sys", "boots"));
  CHECK_EQ(s.getNum(Key::RtcProbeS), 77);
  uint16_t schema = 0;
  kv.getU16("ym-sys", "schema", schema);
  CHECK_EQ(schema, 3);
  CHECK_EQ(kv.writes["ym-sys/schema"], 1);  // written once, at the end
}

TEST(settings_failed_migration_keeps_data_and_retries) {
  g_step1 = g_step2 = 0;
  g_step2Fails = true;
  MemKvStore kv;
  kv.setU16("ym-sys", "schema", 1);
  kv.setU16("ym-sys", "boots", 45);
  {
    Settings s(kv, kChain, 2, 3);
    CHECK(s.begin() == SchemaState::MigrationFailed);
    CHECK(!s.writable());
    CHECK_EQ(s.getU32(Key::BootCount), 0u);  // defaults while half-migrated
    CHECK(!s.setNum(Key::RtcProbeS, 5));
    uint16_t schema = 0;
    kv.getU16("ym-sys", "schema", schema);
    CHECK_EQ(schema, 1);  // not advanced
  }
  // "Power cut" after step 1 already ran: the next boot reruns the whole chain (idempotent).
  g_step2Fails = false;
  Settings s(kv, kChain, 2, 3);
  CHECK(s.begin() == SchemaState::Migrated);
  CHECK_EQ(g_step1, 2);
  CHECK_EQ(s.getU32(Key::BootCount), 45000u);
}

TEST(settings_missing_migration_step_fails_safely) {
  MemKvStore kv;
  kv.setU16("ym-sys", "schema", 1);
  Settings s(kv, nullptr, 0, 2);
  CHECK(s.begin() == SchemaState::MigrationFailed);
}

TEST(settings_newer_schema_is_read_only_with_defaults) {
  MemKvStore kv;
  kv.setU16("ym-sys", "schema", 9);
  kv.setU32("ym-sys", "boot_cnt", 1234);
  Settings s(kv);
  CHECK(s.begin() == SchemaState::Newer);
  CHECK_EQ(s.storedSchema(), 9);
  CHECK_EQ(s.getU32(Key::BootCount), 0u);  // default, newer data not interpreted
  CHECK(!s.setNum(Key::BootCount, 1));
  CHECK(!s.factoryReset());
  uint32_t raw = 0;
  CHECK(kv.getU32("ym-sys", "boot_cnt", raw) && raw == 1234);  // untouched
  uint16_t schema = 0;
  CHECK(kv.getU16("ym-sys", "schema", schema) && schema == 9);
}
