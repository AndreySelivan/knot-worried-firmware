#pragma once
// Non-secret settings in the main NVS partition (FIRMWARE_ARCHITECTURE.md section 15).
// Portable: depends only on KvStore.
#include <stddef.h>
#include <stdint.h>

#include "kv_store.h"

namespace ysettings {

constexpr uint16_t kCurrentSchema = 1;
constexpr uint8_t kMaxWifi = 20;

// One migration step: schema `from` -> `from + 1`. Must be idempotent: if power is
// lost mid-way the whole chain runs again, because the schema is written only at the end.
struct Migration {
  uint16_t from;
  bool (*apply)(ykv::KvStore& kv);
};

enum class SchemaState : uint8_t {
  Fresh,            // no schema yet: initialised to current
  Current,          // already current
  Migrated,         // migrated from an older schema
  Newer,            // written by newer firmware: read defaults, refuse writes
  MigrationFailed,  // a step failed: stored data untouched, defaults in use, retried next boot
};

// Keys with a default (doc section 12). Wi-Fi slots and log keys have their own APIs.
enum class Key : uint8_t {
  BootCount,      // ym-sys/boot_cnt u32
  WifiCount,      // ym-wifi/count u8: not written since 3.3.0 (nothing read it); kept so factory reset erases it
  WifiLast,       // ym-wifi/last u8
  ApIdleMin,      // ym-ap/idle_min u16
  NtpServer,      // ym-net/ntp str
  NtpOn,          // ym-net/ntp_on u8
  ServerUrl,      // ym-net/srv_url str
  SyncOn,         // ym-net/sync_on u8
  TimeSource,     // ym-time/src u8
  OtaPending,     // ym-ota/pending u8: an update was installed, result not known yet
  OtaPrevVer,     // ym-ota/prev_ver str: version before the last update
  RtcProbeS,      // ym-time/probe_s u16: retry interval when the RTC is missing
  LogProfile,     // ym-log/profile u8: 0 work, 1 debug
  SensorCfg,      // ym-sens/cfg blob (core/sensor_config)
  SumToday,       // ym-sum/today blob (core/daily_summary)
  TempRoms,       // ym-sens/roms blob: DS18B20 ROM of each T<n> (core/temp_slots, D108)
  ChannelCfg,     // ym-sens/ch blob: channel settings next to the v5 block (core/sensor_config, D108)
  ChannelNames,   // ym-sens/names blob: local channel names (core/channels, D108)
  ChannelCfg2,    // ym-sens/ch2 blob: 3.5.13 channel settings (main pump, delays, clamp gain, limits; D109)
  ChannelCfg3,    // ym-sens/ch3 blob: 3.6.0 Priority, show, norms, INA226 #3 / #4 (core/sensor_config, D111)
  ChannelNames2,  // ym-sens/nm2 blob: names up to 32 bytes by channel (core/channels, D111)
  ChannelWords,   // ym-sens/words blob: words instead of numbers (core/channels, D111)
  Count_
};

struct KeyDef {
  const char* ns;
  const char* key;
  ykv::Type type;
  int32_t defNum;       // numeric default
  const char* defStr;   // string default (nullptr = empty)
  bool factoryReset;    // erased by factory reset
};

const KeyDef& keyDef(Key k);

// Wi-Fi slot without password (doc section 9). Serialised to exactly 48 bytes.
struct WifiSlot {
  static constexpr uint8_t kVersion = 1;
  static constexpr size_t kSize = 48;
  static constexpr uint8_t kEnabled = 0x01, kHidden = 0x02, kPasswordSet = 0x04;
  uint8_t flags = 0;
  uint8_t priority = 0;
  int8_t lastRssi = 0;
  uint32_t lastOkUtc = 0;
  char ssid[33] = {};
  uint8_t bssid[6] = {};

  void pack(uint8_t out[kSize]) const;
  bool unpack(const uint8_t* in, size_t len);  // false for unknown version or bad size
};

class Settings {
 public:
  explicit Settings(ykv::KvStore& kv, const Migration* migrations = nullptr, size_t migrationCount = 0,
                    uint16_t currentSchema = kCurrentSchema);

  SchemaState begin();
  SchemaState state() const { return state_; }
  uint16_t storedSchema() const { return stored_; }
  bool writable() const { return state_ != SchemaState::Newer && state_ != SchemaState::MigrationFailed; }

  // Numeric keys (u8/i8/u16/u32 stored natively, returned widened).
  int32_t getNum(Key k);
  uint32_t getU32(Key k) { return (uint32_t)getNum(k); }
  bool setNum(Key k, int32_t v);
  // String keys. Returns false if the value does not fit; out is always 0-terminated.
  bool getStr(Key k, char* out, size_t cap);
  bool setStr(Key k, const char* v);
  bool erase(Key k);
  // Blob keys. len: in = capacity, out = stored size.
  bool getBlob(Key k, void* out, size_t& len);
  bool setBlob(Key k, const void* v, size_t len);

  // Increments ym-sys/boot_cnt and returns the new value (the boot_id of this run).
  uint32_t incrementBootCount();

  // Wi-Fi slots 0..19 (without passwords).
  bool getWifiSlot(uint8_t i, WifiSlot& out);
  bool setWifiSlot(uint8_t i, const WifiSlot& s);
  bool eraseWifiSlot(uint8_t i);

  // Erases every settings key marked factoryReset and all Wi-Fi slots.
  bool factoryReset();

 private:
  ykv::KvStore& kv_;
  const Migration* migrations_;
  size_t migrationCount_;
  uint16_t current_;
  uint16_t stored_ = 0;
  SchemaState state_ = SchemaState::Fresh;
};

}  // namespace ysettings
