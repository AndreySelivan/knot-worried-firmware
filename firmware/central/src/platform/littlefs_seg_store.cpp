#include "littlefs_seg_store.h"

#include <LittleFS.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <string.h>

void LittleFsSegStore::pathOf(uint32_t i, char out[32]) const {
  snprintf(out, 32, "%s/s_%06lu.bin", dir_, (unsigned long)i);
}

void LittleFsSegStore::dropCache() {
  if (readFile_) readFile_.close();
  readIdx_ = UINT32_MAX;
}

bool LittleFsSegStore::mount(bool& formatted) {
  formatted = false;
  if (!LittleFS.begin(false, "/littlefs", 10, "spiffs")) {
    if (!LittleFS.format() || !LittleFS.begin(false, "/littlefs", 10, "spiffs")) return false;
    formatted = true;
  }
  return true;
}

bool LittleFsSegStore::ensureDir() { return LittleFS.exists(dir_) || LittleFS.mkdir(dir_); }

bool LittleFsSegStore::list(std::vector<uint32_t>& out) {
  out.clear();
  File dir = LittleFS.open(dir_);
  if (!dir || !dir.isDirectory()) return false;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    const char* n = f.name();
    const char* base = strrchr(n, '/');
    base = base ? base + 1 : n;
    unsigned long idx = 0;
    char tail[8] = {};
    if (sscanf(base, "s_%lu.%4s", &idx, tail) == 2 && strcmp(tail, "bin") == 0) out.push_back((uint32_t)idx);
    f.close();
  }
  dir.close();
  std::sort(out.begin(), out.end());
  return true;
}

bool LittleFsSegStore::create(uint32_t i, const uint8_t* d, size_t n) {
  dropCache();
  char p[32];
  pathOf(i, p);
  File f = LittleFS.open(p, "w");
  if (!f) return false;
  size_t w = f.write(d, n);
  f.close();
  ++creates_;
  bytes_ += w;
  return w == n;
}

bool LittleFsSegStore::append(uint32_t i, const uint8_t* d, size_t n) {
  dropCache();
  char p[32];
  pathOf(i, p);
  if (!LittleFS.exists(p)) return false;
  File f = LittleFS.open(p, "a");
  if (!f) return false;
  size_t w = f.write(d, n);
  f.close();
  ++appends_;
  bytes_ += w;
  return w == n;
}

size_t LittleFsSegStore::size(uint32_t i) {
  char p[32];
  pathOf(i, p);
  File f = LittleFS.open(p, "r");
  if (!f) return 0;
  size_t s = f.size();
  f.close();
  return s;
}

size_t LittleFsSegStore::read(uint32_t i, size_t off, uint8_t* buf, size_t n) {
  if (readIdx_ != i) {
    dropCache();
    char p[32];
    pathOf(i, p);
    readFile_ = LittleFS.open(p, "r");
    if (!readFile_) return 0;
    readIdx_ = i;
  }
  if (!readFile_.seek(off)) return 0;
  size_t got = readFile_.read(buf, n);
  ++reads_;
  readBytes_ += (uint32_t)got;
  return got;
}

bool LittleFsSegStore::remove(uint32_t i) {
  dropCache();
  char p[32];
  pathOf(i, p);
  return LittleFS.remove(p);
}

size_t LittleFsSegStore::capacityBytes() { return LittleFS.totalBytes(); }
