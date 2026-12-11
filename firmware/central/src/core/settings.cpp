#include "settings.h"

#include <stdio.h>
#include <string.h>

using ykv::Type;

namespace ysettings {
namespace {

const char* kSysNs = "ym-sys";
const char* kSchemaKey = "schema";
const char* kWifiNs = "ym-wifi";

const KeyDef kDefs[(size_t)Key::Count_] = {
    {"ym-sys", "boot_cnt", Type::U32, 0, nullptr, false},
    {"ym-wifi", "count", Type::U8, 0, nullptr, true},
    {"ym-wifi", "last", Type::U8, 255, nullptr, true},
    {"ym-ap", "idle_min", Type::U16, 15, nullptr, true},
    {"ym-net", "ntp", Type::Str, 0, "pool.ntp.org", false},
    {"ym-net", "ntp_on", Type::U8, 1, nullptr, false},
    {"ym-net", "srv_url", Type::Str, 0, nullptr, true},
    {"ym-net", "sync_on", Type::U8, 1, nullptr, true},  // server sync on by default (D72)
    {"ym-time", "src", Type::U8, 0, nullptr, false},
    {"ym-ota", "pending", Type::U8, 0, nullptr, false},
    {"ym-ota", "prev_ver", Type::Str, 0, nullptr, false},
    {"ym-time", "probe_s", Type::U16, 300, nullptr, false},
    {"ym-log", "profile", Type::U8, 0, nullptr, false},  // 0 work (default), 1 debug
    {"ym-sens", "cfg", Type::Blob, 0, nullptr, false},
    {"ym-sum", "today", Type::Blob, 0, nullptr, false},
    {"ym-sens", "roms", Type::Blob, 0, nullptr, false},
    {"ym-sens", "ch", Type::Blob, 0, nullptr, false},
    {"ym-sens", "names", Type::Blob, 0, nullptr, false},
    {"ym-sens", "ch2", Type::Blob, 0, nullptr, false},
    {"ym-sens", "ch3", Type::Blob, 0, nullptr, false},
    {"ym-sens", "nm2", Type::Blob, 0, nullptr, false},
    {"ym-sens", "words", Type::Blob, 0, nullptr, false},
};

void slotKey(uint8_t i, char out[4]) { snprintf(out, 4, "w%02u", (unsigned)i); }

void copyStr(char* out, size_t cap, const char* s) {
  if (!cap) return;
  size_t n = s ? strlen(s) : 0;
  if (n >= cap) n = cap - 1;
  if (n) memcpy(out, s, n);
  out[n] = 0;
}

}  // namespace

const KeyDef& keyDef(Key k) { return kDefs[(size_t)k]; }

// ---- WifiSlot ----

void WifiSlot::pack(uint8_t out[kSize]) const {
  memset(out, 0, kSize);
  out[0] = kVersion;
  out[1] = flags;
  out[2] = priority;
  out[3] = (uint8_t)lastRssi;
  out[4] = (uint8_t)lastOkUtc; out[5] = (uint8_t)(lastOkUtc >> 8);
  out[6] = (uint8_t)(lastOkUtc >> 16); out[7] = (uint8_t)(lastOkUtc >> 24);
  memcpy(out + 8, ssid, 32);  // ssid[32] is always 0
  memcpy(out + 41, bssid, 6);
  // out[40] (ssid terminator) and out[47] stay 0
}

bool WifiSlot::unpack(const uint8_t* in, size_t len) {
  if (len != kSize || in[0] != kVersion) return false;
  flags = in[1];
  priority = in[2];
  lastRssi = (int8_t)in[3];
  lastOkUtc = (uint32_t)in[4] | ((uint32_t)in[5] << 8) | ((uint32_t)in[6] << 16) | ((uint32_t)in[7] << 24);
  memcpy(ssid, in + 8, 32);
  ssid[32] = 0;
  memcpy(bssid, in + 41, 6);
  return true;
}

// ---- Settings ----

Settings::Settings(ykv::KvStore& kv, const Migration* m, size_t n, uint16_t current)
    : kv_(kv), migrations_(m), migrationCount_(n), current_(current) {}

SchemaState Settings::begin() {
  uint16_t schema = 0;
  if (!kv_.getU16(kSysNs, kSchemaKey, schema)) {
    stored_ = current_;
    kv_.setU16(kSysNs, kSchemaKey, current_);
    return state_ = SchemaState::Fresh;
  }
  stored_ = schema;
  if (schema == current_) return state_ = SchemaState::Current;
  if (schema > current_) return state_ = SchemaState::Newer;

  for (uint16_t from = schema; from < current_; ++from) {
    const Migration* step = nullptr;
    for (size_t i = 0; i < migrationCount_; ++i)
      if (migrations_[i].from == from) step = &migrations_[i];
    if (!step || !step->apply(kv_)) return state_ = SchemaState::MigrationFailed;
  }
  if (!kv_.setU16(kSysNs, kSchemaKey, current_)) return state_ = SchemaState::MigrationFailed;
  stored_ = current_;
  return state_ = SchemaState::Migrated;
}

int32_t Settings::getNum(Key k) {
  const KeyDef& d = keyDef(k);
  if (!writable()) return d.defNum;  // newer or half-migrated data is not interpreted
  switch (d.type) {
    case Type::U8:  { uint8_t v;  return kv_.getU8(d.ns, d.key, v) ? v : d.defNum; }
    case Type::I8:  { int8_t v;   return kv_.getI8(d.ns, d.key, v) ? v : d.defNum; }
    case Type::U16: { uint16_t v; return kv_.getU16(d.ns, d.key, v) ? v : d.defNum; }
    case Type::U32: { uint32_t v; return kv_.getU32(d.ns, d.key, v) ? (int32_t)v : d.defNum; }
    default:        return d.defNum;
  }
}

bool Settings::setNum(Key k, int32_t v) {
  const KeyDef& d = keyDef(k);
  if (!writable()) return false;
  switch (d.type) {
    case Type::U8:  return kv_.setU8(d.ns, d.key, (uint8_t)v);
    case Type::I8:  return kv_.setI8(d.ns, d.key, (int8_t)v);
    case Type::U16: return kv_.setU16(d.ns, d.key, (uint16_t)v);
    case Type::U32: return kv_.setU32(d.ns, d.key, (uint32_t)v);
    default:        return false;
  }
}

bool Settings::getStr(Key k, char* out, size_t cap) {
  const KeyDef& d = keyDef(k);
  if (d.type != Type::Str || !cap) return false;
  if (writable()) {
    size_t n = cap;
    ykv::Result r = kv_.get(d.ns, d.key, Type::Str, out, &n);
    if (r == ykv::Result::Ok) return true;
    if (r == ykv::Result::TooSmall) { out[0] = 0; return false; }
  }
  copyStr(out, cap, d.defStr);
  return !d.defStr || strlen(d.defStr) < cap;
}

bool Settings::setStr(Key k, const char* v) {
  const KeyDef& d = keyDef(k);
  return d.type == Type::Str && writable() && kv_.setStr(d.ns, d.key, v);
}

bool Settings::erase(Key k) {
  const KeyDef& d = keyDef(k);
  return writable() && kv_.erase(d.ns, d.key) == ykv::Result::Ok;
}

bool Settings::getBlob(Key k, void* out, size_t& len) {
  const KeyDef& d = keyDef(k);
  return d.type == Type::Blob && writable() && kv_.getBlob(d.ns, d.key, out, len);
}

bool Settings::setBlob(Key k, const void* v, size_t len) {
  const KeyDef& d = keyDef(k);
  return d.type == Type::Blob && writable() && kv_.setBlob(d.ns, d.key, v, len);
}

uint32_t Settings::incrementBootCount() {
  uint32_t n = getU32(Key::BootCount) + 1;
  setNum(Key::BootCount, (int32_t)n);
  return n;
}

bool Settings::getWifiSlot(uint8_t i, WifiSlot& out) {
  if (i >= kMaxWifi || !writable()) return false;
  char key[4];
  slotKey(i, key);
  uint8_t buf[WifiSlot::kSize + 1];
  size_t len = sizeof(buf);
  if (!kv_.getBlob(kWifiNs, key, buf, len)) return false;
  return out.unpack(buf, len);
}

bool Settings::setWifiSlot(uint8_t i, const WifiSlot& s) {
  if (i >= kMaxWifi || !writable()) return false;
  char key[4];
  slotKey(i, key);
  uint8_t buf[WifiSlot::kSize];
  s.pack(buf);
  return kv_.setBlob(kWifiNs, key, buf, sizeof(buf));
}

bool Settings::eraseWifiSlot(uint8_t i) {
  if (i >= kMaxWifi || !writable()) return false;
  char key[4];
  slotKey(i, key);
  return kv_.erase(kWifiNs, key) == ykv::Result::Ok;
}

bool Settings::factoryReset() {
  if (!writable()) return false;
  bool ok = kv_.eraseNamespace(kWifiNs) == ykv::Result::Ok;
  for (size_t i = 0; i < (size_t)Key::Count_; ++i) {
    const KeyDef& d = kDefs[i];
    if (d.factoryReset) ok &= kv_.erase(d.ns, d.key) == ykv::Result::Ok;
  }
  return ok;
}

}  // namespace ysettings
