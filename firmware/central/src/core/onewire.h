#pragma once
// 1-Wire bus logic over a bit-level interface (device: platform/gpio_onewire, bit-banged with
// interrupts off per slot; host tests: simulated DS18B20s), ROM search, DS18B20. Portable.
#include <stddef.h>
#include <stdint.h>

namespace ysens {

class OneWireBits {
 public:
  virtual ~OneWireBits() = default;
  virtual bool reset() = 0;  // true = presence pulse seen
  virtual void writeBit(bool b) = 0;
  virtual bool readBit() = 0;
  virtual void delayMs(uint32_t ms) = 0;
};

uint8_t crc8Maxim(const uint8_t* d, size_t n);  // poly 0x31 reflected (0x8C), init 0

class OneWire {
 public:
  explicit OneWire(OneWireBits& b) : b_(b) {}
  bool reset() { return b_.reset(); }
  void write(uint8_t v);
  uint8_t read();
  void select(const uint8_t rom[8]);  // Match ROM
  void skip();                        // Skip ROM (all devices)
  // Finds up to `cap` devices with a valid ROM CRC, sorted ascending. Returns the count.
  size_t search(uint8_t (*roms)[8], size_t cap);
  OneWireBits& bits() { return b_; }

 private:
  OneWireBits& b_;
};

constexpr uint8_t kDs18b20Family = 0x28;
constexpr uint32_t kDs18b20ConvertMs = 750;  // 12-bit

// Scratchpad (9 bytes) to milli-degrees. False on bad CRC, an all-zero pad or out of the
// sensor's range. powerOn is set for 85.000 C, the value before the first conversion.
bool ds18b20Decode(const uint8_t sp[9], int32_t& milliC, bool& powerOn);

class Ds18b20Bus {
 public:
  explicit Ds18b20Bus(OneWire& ow) : ow_(ow) {}
  bool startConversion();  // all sensors at once; false = nobody answered
  bool read(const uint8_t rom[8], int32_t& milliC, bool& powerOn);

 private:
  OneWire& ow_;
};

}  // namespace ysens
