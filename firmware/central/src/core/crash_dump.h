#pragma once
// Core dump left by a crash before this start (D114). Portable (host tests): the platform reads the partition and
// calls the ESP-IDF core dump API through DumpSource; this decides what the start reports and whether to erase.
//
// The partition starts with the image size (u32) written by the panic handler. ESP-IDF itself treats 0xFFFFFFFF as a
// blank partition, but esp_core_dump_image_check() then returns ESP_ERR_INVALID_SIZE, the same code as for a size that
// is garbage; ESP_ERR_NOT_FOUND only means there is no coredump partition (checked in libespcoredump.a of core 3.3.12,
// esp_core_dump_partition_and_size_get). esp_core_dump_image_erase() leaves the size word at 0xFFFFFFFF again. So the
// size word is read first: blank = no dump, nothing reported (3.6.2 reported "unreadable" at every start, D114).
#include <stddef.h>
#include <stdint.h>

namespace ycrash {

constexpr uint32_t kBlankSize = 0xFFFFFFFFu;  // erased flash: the partition holds no dump

// What the summary of a readable dump gives (esp_core_dump_summary_t, ELF format).
struct Summary {
  char task[17] = {};     // task that crashed (exc_task, up to 16 chars, not always terminated)
  uint32_t pc = 0;        // exc_pc
  uint32_t cause = 0;     // ex_info.exc_cause (EXCCAUSE)
  bool btCorrupted = false;
  char elfSha[17] = {};   // hex prefix of the ELF SHA-256 of the build that wrote the dump ("" = unknown)
};

class DumpSource {
 public:
  virtual ~DumpSource() = default;
  virtual bool partitionFound() = 0;
  virtual bool readSizeWord(uint32_t& size) = 0;  // first u32 of the partition; false = flash read error
  virtual int32_t imageCheck() = 0;               // esp_core_dump_image_check(): 0 = ESP_OK, else the esp_err
  virtual bool summary(Summary& s) = 0;           // esp_core_dump_get_summary() == ESP_OK
  virtual void erase() = 0;                       // esp_core_dump_image_erase()
};

enum class Found : uint8_t { None, Unreadable, Dump };

struct Report {
  Found found = Found::None;
  int32_t err = 0;       // Unreadable: esp_err of the check (0 = the summary failed, -1 = the size word read failed)
  uint32_t sizeWord = 0;
  uint8_t bits = 0;      // ylog::CRASH_* bits of the CRASH_DUMP record
  uint8_t cause = 0;     // EXCCAUSE, 255 if larger
  Summary s;
  char line[160] = {};   // Update screen and USB log
};

// Reads the dump through src and erases it when one was there (readable or not). mySha: hex ELF SHA-256 (prefix) of
// the running build.
Report readDump(DumpSource& src, const char* mySha);

}  // namespace ycrash
