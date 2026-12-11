#pragma once
// DS18B20 numbers pinned to the sensor ROM (D108): T<n> stays the same sensor across restarts, also when another
// sensor is added or removed (the ROM search order is sorted by ROM, so a new sensor could shift the numbers).
// Stored as one versioned blob ym-sens/roms. Portable.
#include <stddef.h>
#include <stdint.h>

#include "sensor_config.h"

namespace ysens {

constexpr uint8_t kNoSlot = 0xFF;

struct RomSlots {
  static constexpr uint8_t kVersion = 1;
  static constexpr size_t kPackedSize = 2 + kMaxTemps * 8;  // version, used mask, 8 ROMs

  uint8_t used = 0;                // bit n: slot n (T<n+1>) holds a ROM
  uint8_t rom[kMaxTemps][8] = {};

  // Gives each found ROM (found[i]) its slot in slotOf[i]: the slot it had before; a new ROM takes the first free
  // slot, or else the first slot whose ROM is not among the found ones; kNoSlot when all 8 slots hold ROMs found
  // now. Without a stored table the slots follow the search order (T1 = first ROM, as up to 3.5.11).
  // True: the table changed (save it).
  bool assign(const uint8_t (*found)[8], size_t n, uint8_t* slotOf);
  void clear() { used = 0; }
  void pack(uint8_t out[kPackedSize]) const;
  bool unpack(const uint8_t* in, size_t len);  // false: unknown version or size (table stays empty)
};

}  // namespace ysens
