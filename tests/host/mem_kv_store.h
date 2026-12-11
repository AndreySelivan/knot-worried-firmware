#pragma once
// In-memory KvStore with NVS-like semantics and write counters for tests.
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/kv_store.h"

class MemKvStore : public ykv::KvStore {
 public:
  struct Item {
    ykv::Type type;
    std::vector<uint8_t> bytes;
  };
  std::map<std::string, Item> items;   // "ns/key"
  std::map<std::string, int> writes;   // successful set() per "ns/key"
  int failSetsAfter = -1;              // >=0: that many sets succeed, then all fail
  bool failGets = false;               // every get() fails with Error (a store that cannot be read)

  static std::string k(const char* ns, const char* key) { return std::string(ns) + "/" + key; }

  ykv::Result get(const char* ns, const char* key, ykv::Type t, void* buf, size_t* len) override {
    if (failGets) return ykv::Result::Error;
    auto it = items.find(k(ns, key));
    if (it == items.end()) return ykv::Result::NotFound;
    if (it->second.type != t) return ykv::Result::TypeMismatch;
    const auto& b = it->second.bytes;
    if (t == ykv::Type::Str || t == ykv::Type::Blob) {
      if (*len < b.size()) { *len = b.size(); return ykv::Result::TooSmall; }
      *len = b.size();
    }
    std::memcpy(buf, b.data(), b.size());
    return ykv::Result::Ok;
  }
  ykv::Result set(const char* ns, const char* key, ykv::Type t, const void* buf, size_t len) override {
    if (std::strlen(ns) > ykv::kMaxNameLen || std::strlen(key) > ykv::kMaxNameLen) return ykv::Result::Error;
    if (failSetsAfter == 0) return ykv::Result::Error;
    if (failSetsAfter > 0) --failSetsAfter;
    const uint8_t* p = (const uint8_t*)buf;
    items[k(ns, key)] = {t, std::vector<uint8_t>(p, p + len)};
    writes[k(ns, key)]++;
    return ykv::Result::Ok;
  }
  ykv::Result erase(const char* ns, const char* key) override {
    items.erase(k(ns, key));
    return ykv::Result::Ok;
  }
  ykv::Result eraseNamespace(const char* ns) override {
    std::string pre = std::string(ns) + "/";
    for (auto it = items.begin(); it != items.end();)
      it = it->first.compare(0, pre.size(), pre) == 0 ? items.erase(it) : std::next(it);
    return ykv::Result::Ok;
  }
  bool has(const char* ns, const char* key) const { return items.count(k(ns, key)) > 0; }
};
