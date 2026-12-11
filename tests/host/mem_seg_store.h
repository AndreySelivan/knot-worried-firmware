#pragma once
// In-memory SegmentStore with power-cut injection for tests.
#include <cstring>
#include <map>
#include <vector>

#include "core/seg_store.h"

class MemSegStore : public ylog::SegmentStore {
 public:
  explicit MemSegStore(size_t capacity) : capacity_(capacity) {}
  std::map<uint32_t, std::vector<uint8_t>> files;
  int tearNextWriteAt = -1;  // >=0: next create/append stores only that many bytes and fails
  bool failNextWrite = false;
  int creates = 0, appends = 0, reads = 0;

  bool list(std::vector<uint32_t>& out) override {
    out.clear();
    for (auto& f : files) out.push_back(f.first);
    return true;
  }
  bool create(uint32_t i, const uint8_t* d, size_t n) override {
    ++creates;
    files[i].clear();
    return write(i, d, n);
  }
  bool append(uint32_t i, const uint8_t* d, size_t n) override {
    ++appends;
    if (!files.count(i)) return false;
    return write(i, d, n);
  }
  size_t size(uint32_t i) override { return files.count(i) ? files[i].size() : 0; }
  size_t read(uint32_t i, size_t off, uint8_t* buf, size_t n) override {
    ++reads;
    if (!files.count(i)) return 0;
    auto& f = files[i];
    if (off >= f.size()) return 0;
    size_t k = std::min(n, f.size() - off);
    std::memcpy(buf, f.data() + off, k);
    return k;
  }
  bool remove(uint32_t i) override { return files.erase(i) > 0; }
  size_t capacityBytes() override { return capacity_; }

 private:
  bool write(uint32_t i, const uint8_t* d, size_t n) {
    if (failNextWrite) { failNextWrite = false; return false; }
    if (tearNextWriteAt >= 0) {
      size_t k = std::min((size_t)tearNextWriteAt, n);
      files[i].insert(files[i].end(), d, d + k);
      tearNextWriteAt = -1;
      return false;
    }
    files[i].insert(files[i].end(), d, d + n);
    return true;
  }
  size_t capacity_;
};
