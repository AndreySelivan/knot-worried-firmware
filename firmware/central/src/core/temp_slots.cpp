#include "temp_slots.h"

#include <string.h>

namespace ysens {

bool RomSlots::assign(const uint8_t (*found)[8], size_t n, uint8_t* slotOf) {
  bool changed = false;
  uint8_t foundMask = 0;  // slots whose ROM is among the found ones
  for (size_t i = 0; i < n; ++i) {
    slotOf[i] = kNoSlot;
    for (uint8_t s = 0; s < kMaxTemps; ++s)
      if ((used >> s & 1) && memcmp(rom[s], found[i], 8) == 0) {
        slotOf[i] = s;
        foundMask |= (uint8_t)(1u << s);
        break;
      }
  }
  for (size_t i = 0; i < n; ++i) {
    if (slotOf[i] != kNoSlot) continue;
    uint8_t pick = kNoSlot;
    for (uint8_t s = 0; s < kMaxTemps && pick == kNoSlot; ++s)
      if (!(used >> s & 1)) pick = s;
    for (uint8_t s = 0; s < kMaxTemps && pick == kNoSlot; ++s)
      if (!(foundMask >> s & 1)) pick = s;  // a sensor not connected now gives up its number
    if (pick == kNoSlot) continue;
    memcpy(rom[pick], found[i], 8);
    used |= (uint8_t)(1u << pick);
    foundMask |= (uint8_t)(1u << pick);
    slotOf[i] = pick;
    changed = true;
  }
  return changed;
}

void RomSlots::pack(uint8_t out[kPackedSize]) const {
  out[0] = kVersion;
  out[1] = used;
  for (uint8_t s = 0; s < kMaxTemps; ++s) {
    if (used >> s & 1) memcpy(out + 2 + s * 8, rom[s], 8);
    else memset(out + 2 + s * 8, 0, 8);
  }
}

bool RomSlots::unpack(const uint8_t* in, size_t len) {
  if (len != kPackedSize || in[0] != kVersion) return false;
  used = in[1];
  memcpy(rom, in + 2, sizeof(rom));
  return true;
}

}  // namespace ysens
