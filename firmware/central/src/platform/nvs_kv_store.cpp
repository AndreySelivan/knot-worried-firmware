#include "nvs_kv_store.h"

#include <nvs.h>
#include <nvs_flash.h>
#include <string.h>

#include "../core/nvs_open.h"

using ykv::Result;
using ykv::Type;

namespace {

Result map(esp_err_t e) {
  switch (e) {
    case ESP_OK: return Result::Ok;
    case ESP_ERR_NVS_NOT_FOUND: return Result::NotFound;
    case ESP_ERR_NVS_TYPE_MISMATCH: return Result::TypeMismatch;
    case ESP_ERR_NVS_INVALID_LENGTH: return Result::TooSmall;
    default: return Result::Error;
  }
}

struct Handle {
  nvs_handle_t h = 0;
  esp_err_t err;
  Handle(const char* label, const char* ns, nvs_open_mode_t mode) { err = nvs_open_from_partition(label, ns, mode, &h); }
  ~Handle() { if (err == ESP_OK) nvs_close(h); }
};

void wipe(void* p, size_t n) {
  volatile uint8_t* v = (volatile uint8_t*)p;
  while (n--) *v++ = 0;
}

// True when the key already holds exactly this value: then nothing is written to flash.
// Strings and blobs up to 256 bytes are compared (all our settings and secrets are smaller).
bool alreadyStored(nvs_handle_t h, const char* key, Type t, const void* buf, size_t len) {
  switch (t) {
    case Type::U8:  { uint8_t v;  return nvs_get_u8(h, key, &v) == ESP_OK && v == *(const uint8_t*)buf; }
    case Type::I8:  { int8_t v;   return nvs_get_i8(h, key, &v) == ESP_OK && v == *(const int8_t*)buf; }
    case Type::U16: { uint16_t v; return nvs_get_u16(h, key, &v) == ESP_OK && v == *(const uint16_t*)buf; }
    case Type::U32: { uint32_t v; return nvs_get_u32(h, key, &v) == ESP_OK && v == *(const uint32_t*)buf; }
    case Type::Str:
    case Type::Blob: {
      size_t want = t == Type::Str ? strlen((const char*)buf) + 1 : len;
      size_t n = 0;
      esp_err_t e = t == Type::Str ? nvs_get_str(h, key, nullptr, &n) : nvs_get_blob(h, key, nullptr, &n);
      if (e != ESP_OK || n != want || n > 256) return false;
      uint8_t tmp[256];
      e = t == Type::Str ? nvs_get_str(h, key, (char*)tmp, &n) : nvs_get_blob(h, key, tmp, &n);
      bool same = e == ESP_OK && memcmp(tmp, buf, n) == 0;
      wipe(tmp, sizeof(tmp));  // may be a secret from nvs_sec
      return same;
    }
  }
  return false;
}

}  // namespace

namespace {

struct EspNvsOps : ykv::NvsOps {
  int32_t init(const char* label) override { return (int32_t)nvs_flash_init_partition(label); }
  int32_t erase(const char* label) override { return (int32_t)nvs_flash_erase_partition(label); }
};

EspNvsOps espOps;
ykv::EarlyNvs early;  // written before setup() (one task), read by begin() in setup()

}  // namespace

void NvsKvStore::openEarly(const char* partitionLabel) { early.open(espOps, partitionLabel, true); }

bool NvsKvStore::begin() {
  ykv::OpenResult r = early.take(espOps, label_, eraseIfUnusable_);
  initError_ = r.initError;
  erased_ = r.erased;      // main settings: erased and started clean, as before 3.6.2 (now logged)
  unusable_ = r.unusable;  // secrets: the device key is never erased by the firmware alone (D72, D114)
  return r.ok;
}

bool NvsKvStore::eraseUnusable() {
  if (!unusable_) return false;
  if (nvs_flash_erase_partition(label_) != ESP_OK || nvs_flash_init_partition(label_) != ESP_OK) return false;
  unusable_ = false;
  erased_ = true;
  return true;
}

Result NvsKvStore::get(const char* ns, const char* key, Type t, void* buf, size_t* len) {
  Handle h(label_, ns, NVS_READONLY);
  if (h.err != ESP_OK) return map(h.err);
  switch (t) {
    case Type::U8:  return map(nvs_get_u8(h.h, key, (uint8_t*)buf));
    case Type::I8:  return map(nvs_get_i8(h.h, key, (int8_t*)buf));
    case Type::U16: return map(nvs_get_u16(h.h, key, (uint16_t*)buf));
    case Type::U32: return map(nvs_get_u32(h.h, key, (uint32_t*)buf));
    case Type::Str: return map(nvs_get_str(h.h, key, (char*)buf, len));
    case Type::Blob: return map(nvs_get_blob(h.h, key, buf, len));
  }
  return Result::Error;
}

Result NvsKvStore::set(const char* ns, const char* key, Type t, const void* buf, size_t len) {
  Handle h(label_, ns, NVS_READWRITE);
  if (h.err != ESP_OK) return map(h.err);
  if (alreadyStored(h.h, key, t, buf, len)) {
    ++skipped_;
    return Result::Ok;
  }
  ++writes_;
  esp_err_t e = ESP_FAIL;
  switch (t) {
    case Type::U8:  e = nvs_set_u8(h.h, key, *(const uint8_t*)buf); break;
    case Type::I8:  e = nvs_set_i8(h.h, key, *(const int8_t*)buf); break;
    case Type::U16: e = nvs_set_u16(h.h, key, *(const uint16_t*)buf); break;
    case Type::U32: e = nvs_set_u32(h.h, key, *(const uint32_t*)buf); break;
    case Type::Str: e = nvs_set_str(h.h, key, (const char*)buf); break;
    case Type::Blob: e = nvs_set_blob(h.h, key, buf, len); break;
  }
  if (e == ESP_OK) e = nvs_commit(h.h);
  return map(e);
}

Result NvsKvStore::erase(const char* ns, const char* key) {
  Handle h(label_, ns, NVS_READWRITE);
  if (h.err != ESP_OK) return h.err == ESP_ERR_NVS_NOT_FOUND ? Result::Ok : map(h.err);
  esp_err_t e = nvs_erase_key(h.h, key);
  if (e == ESP_ERR_NVS_NOT_FOUND) return Result::Ok;
  if (e == ESP_OK) e = nvs_commit(h.h);
  return map(e);
}

Result NvsKvStore::eraseNamespace(const char* ns) {
  Handle h(label_, ns, NVS_READWRITE);
  if (h.err != ESP_OK) return h.err == ESP_ERR_NVS_NOT_FOUND ? Result::Ok : map(h.err);
  esp_err_t e = nvs_erase_all(h.h);
  if (e == ESP_OK) e = nvs_commit(h.h);
  return map(e);
}
