#pragma once
// Small key-value storage interface. Device: NVS partition (platform/nvs_kv_store).
// Host tests: in-memory fake. Semantics follow NVS: typed values, namespace and key
// names up to 15 characters.
#include <stddef.h>
#include <stdint.h>

namespace ykv {

enum class Type : uint8_t { U8, I8, U16, U32, Str, Blob };
enum class Result : uint8_t { Ok, NotFound, TypeMismatch, TooSmall, Error };

constexpr size_t kMaxNameLen = 15;

class KvStore {
 public:
  virtual ~KvStore() = default;
  // len: in = buffer size, out = value size (Str: including the terminating 0).
  virtual Result get(const char* ns, const char* key, Type t, void* buf, size_t* len) = 0;
  virtual Result set(const char* ns, const char* key, Type t, const void* buf, size_t len) = 0;
  virtual Result erase(const char* ns, const char* key) = 0;      // Ok also if absent
  virtual Result eraseNamespace(const char* ns) = 0;               // Ok also if absent

  // Typed helpers.
  bool getU8(const char* ns, const char* k, uint8_t& v) { size_t n = 1; return get(ns, k, Type::U8, &v, &n) == Result::Ok; }
  bool getI8(const char* ns, const char* k, int8_t& v) { size_t n = 1; return get(ns, k, Type::I8, &v, &n) == Result::Ok; }
  bool getU16(const char* ns, const char* k, uint16_t& v) { size_t n = 2; return get(ns, k, Type::U16, &v, &n) == Result::Ok; }
  bool getU32(const char* ns, const char* k, uint32_t& v) { size_t n = 4; return get(ns, k, Type::U32, &v, &n) == Result::Ok; }
  bool setU8(const char* ns, const char* k, uint8_t v) { return set(ns, k, Type::U8, &v, 1) == Result::Ok; }
  bool setI8(const char* ns, const char* k, int8_t v) { return set(ns, k, Type::I8, &v, 1) == Result::Ok; }
  bool setU16(const char* ns, const char* k, uint16_t v) { return set(ns, k, Type::U16, &v, 2) == Result::Ok; }
  bool setU32(const char* ns, const char* k, uint32_t v) { return set(ns, k, Type::U32, &v, 4) == Result::Ok; }
  bool getStr(const char* ns, const char* k, char* out, size_t cap) {
    size_t n = cap;
    return get(ns, k, Type::Str, out, &n) == Result::Ok;
  }
  bool setStr(const char* ns, const char* k, const char* v);
  bool getBlob(const char* ns, const char* k, void* out, size_t& len) {
    return get(ns, k, Type::Blob, out, &len) == Result::Ok;
  }
  bool setBlob(const char* ns, const char* k, const void* v, size_t len) {
    return set(ns, k, Type::Blob, v, len) == Result::Ok;
  }
};

inline bool KvStore::setStr(const char* ns, const char* k, const char* v) {
  size_t n = 0;
  while (v[n]) ++n;
  return set(ns, k, Type::Str, v, n + 1) == Result::Ok;
}

}  // namespace ykv
