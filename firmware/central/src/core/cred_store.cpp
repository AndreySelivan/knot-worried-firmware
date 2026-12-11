#include "cred_store.h"

#include <stdio.h>
#include <string.h>

using ykv::Type;

namespace ycred {
namespace {

const char* kNs = "ym-cred";

bool validId(CredId id) { return id < CRED_COUNT && id != 1; }

}  // namespace

const char* CredStore::keyName(CredId id, char buf[8]) {
  switch (id) {
    case CRED_AP_PASS: return "ap_pass";
    case CRED_SERVER_TOKEN: return "srv_token";
    default:
      snprintf(buf, 8, "wp%02u", (unsigned)(uint8_t)(id - CRED_WIFI_PASS_0) % 100u);
      return buf;
  }
}

void CredStore::wipe(void* p, size_t n) {
  volatile uint8_t* v = (volatile uint8_t*)p;
  while (n--) *v++ = 0;
}

State CredStore::begin() {
  uint16_t schema = 0;
  if (!kv_.getU16(kNs, "schema", schema)) {
    kv_.setU16(kNs, "schema", kCurrentSchema);
    return state_ = State::Fresh;
  }
  if (schema > kCurrentSchema) return state_ = State::Newer;
  if (schema < kCurrentSchema) kv_.setU16(kNs, "schema", kCurrentSchema);
  return state_ = State::Current;
}

bool CredStore::get(CredId id, char* out, size_t cap) { return read(id, out, cap) == ykv::Result::Ok; }

ykv::Result CredStore::read(CredId id, char* out, size_t cap) {
  if (!cap) return ykv::Result::TooSmall;
  out[0] = 0;
  if (!validId(id) || !writable()) return ykv::Result::Error;
  char kb[8];
  size_t n = cap;
  ykv::Result r = kv_.get(kNs, keyName(id, kb), Type::Str, out, &n);
  if (r != ykv::Result::Ok) wipe(out, cap);
  return r;
}

bool CredStore::set(CredId id, const char* value) {
  if (!validId(id) || !writable()) return false;
  if (id >= CRED_WIFI_PASS_0 && strlen(value) > 64) return false;  // WPA2: 63 chars or 64 hex
  char kb[8];
  return kv_.setStr(kNs, keyName(id, kb), value);
}

bool CredStore::isSet(CredId id) {
  if (!validId(id) || !writable()) return false;
  char kb[8];
  size_t n = 0;
  uint8_t dummy;
  ykv::Result r = kv_.get(kNs, keyName(id, kb), Type::Str, &dummy, &n);
  return r == ykv::Result::Ok || r == ykv::Result::TooSmall;
}

bool CredStore::erase(CredId id) {
  if (!validId(id) || !writable()) return false;
  char kb[8];
  return kv_.erase(kNs, keyName(id, kb)) == ykv::Result::Ok;
}

bool CredStore::validApPassword(const char* p) {
  size_t n = strlen(p);
  if (n < 8 || n > 63) return false;
  for (size_t i = 0; i < n; ++i)
    if ((unsigned char)p[i] < 0x20 || (unsigned char)p[i] > 0x7E) return false;
  return true;
}

bool CredStore::setApPassword(const char* p) {
  if (!p[0]) return erase(CRED_AP_PASS);
  return validApPassword(p) && set(CRED_AP_PASS, p);
}

bool CredStore::factoryReset() {
  if (!writable()) return false;
  bool ok = erase(CRED_AP_PASS);  // the server key stays (contract v1, D72)
  for (uint8_t i = 0; i < kWifiSlots; ++i) ok &= erase(wifiPass(i));
  return ok;
}

}  // namespace ycred
