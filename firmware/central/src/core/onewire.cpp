#include "onewire.h"

#include <string.h>

#include <algorithm>
#include <array>

namespace ysens {

uint8_t crc8Maxim(const uint8_t* d, size_t n) {
  uint8_t c = 0;
  for (size_t i = 0; i < n; ++i) {
    uint8_t x = d[i];
    for (int b = 0; b < 8; ++b) {
      uint8_t mix = (c ^ x) & 1;
      c >>= 1;
      if (mix) c ^= 0x8C;
      x >>= 1;
    }
  }
  return c;
}

void OneWire::write(uint8_t v) {
  for (int i = 0; i < 8; ++i) b_.writeBit((v >> i) & 1);
}

uint8_t OneWire::read() {
  uint8_t v = 0;
  for (int i = 0; i < 8; ++i)
    if (b_.readBit()) v |= (uint8_t)(1 << i);
  return v;
}

void OneWire::select(const uint8_t rom[8]) {
  write(0x55);
  for (int i = 0; i < 8; ++i) write(rom[i]);
}

void OneWire::skip() { write(0xCC); }

// Maxim application note 187: walk the ROM tree, one device per pass.
size_t OneWire::search(uint8_t (*roms)[8], size_t cap) {
  size_t found = 0;
  uint8_t rom[8] = {};
  int lastDiscrepancy = -1;
  bool done = false;
  for (int pass = 0; pass < 64 && !done && found < cap; ++pass) {
    if (!b_.reset()) break;
    write(0xF0);
    int discrepancy = -1;
    bool lost = false;
    for (int bit = 0; bit < 64 && !lost; ++bit) {
      bool a = b_.readBit(), b = b_.readBit();
      bool dir;
      if (a && b) {  // nobody answered (device removed mid-search)
        lost = true;
        break;
      }
      if (a != b) {
        dir = a;
      } else if (bit == lastDiscrepancy) {
        dir = true;
      } else if (bit > lastDiscrepancy) {
        dir = false;
        discrepancy = bit;
      } else {
        dir = (rom[bit / 8] >> (bit % 8)) & 1;
        if (!dir) discrepancy = bit;
      }
      if (dir) rom[bit / 8] |= (uint8_t)(1 << (bit % 8));
      else rom[bit / 8] &= (uint8_t)~(1 << (bit % 8));
      b_.writeBit(dir);
    }
    if (lost) break;
    lastDiscrepancy = discrepancy;
    done = discrepancy < 0;
    if (crc8Maxim(rom, 7) == rom[7] && rom[0] != 0) memcpy(roms[found++], rom, 8);
  }
  std::sort(reinterpret_cast<std::array<uint8_t, 8>*>(roms),
            reinterpret_cast<std::array<uint8_t, 8>*>(roms) + found);
  return found;
}

bool ds18b20Decode(const uint8_t sp[9], int32_t& milliC, bool& powerOn) {
  powerOn = false;
  bool zero = true;
  for (int i = 0; i < 9; ++i) zero &= sp[i] == 0;
  if (zero || crc8Maxim(sp, 8) != sp[8]) return false;
  int16_t raw = (int16_t)(sp[1] << 8 | sp[0]);
  milliC = (int32_t)raw * 1000 / 16;  // 12-bit: 1/16 C per step
  if (milliC < -55000 || milliC > 125000) return false;
  powerOn = raw == 0x0550;
  return true;
}

bool Ds18b20Bus::startConversion() {
  if (!ow_.reset()) return false;
  ow_.skip();
  ow_.write(0x44);
  return true;
}

bool Ds18b20Bus::read(const uint8_t rom[8], int32_t& milliC, bool& powerOn) {
  if (!ow_.reset()) return false;
  ow_.select(rom);
  ow_.write(0xBE);
  uint8_t sp[9];
  for (int i = 0; i < 9; ++i) sp[i] = ow_.read();
  return ds18b20Decode(sp, milliC, powerOn);
}

}  // namespace ysens
