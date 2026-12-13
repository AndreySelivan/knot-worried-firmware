// Opening NVS at start (D114, 3.6.3): an unusable "nvs" must not cost the secrets. The Arduino core's initArduino()
// is modelled as in core 3.3.12 (cores/esp32/esp32-hal-misc.c): nvs_flash_init() of "nvs" and, on NO_FREE_PAGES or
// NEW_VERSION_FOUND, an erase of the FIRST NVS partition of the table (nvs_sec here), then nvs_flash_init() again.
#include "test.h"

#include <string>
#include <vector>

#include "core/nvs_open.h"

using ykv::OpenResult;

namespace {

enum class Part { Good, NoFreePages, NewVersion, ReadError };

struct Partition {
  std::string label;
  Part state = Part::Good;
  bool open = false;
  std::string data;  // stands for what the partition holds
  int erases = 0;
};

// Table order as in partitions/yacht_16MB_ota_littlefs.csv: nvs_sec (0x9000) before nvs (0x610000).
struct FakeFlash : ykv::NvsOps {
  std::vector<Partition> parts{{"nvs_sec", Part::Good, false, "device key + Wi-Fi", 0},
                               {"nvs", Part::Good, false, "settings", 0}};
  bool eraseFails = false;

  Partition* find(const char* label) {
    for (auto& p : parts)
      if (p.label == label) return &p;
    return nullptr;
  }
  int32_t init(const char* label) override {
    Partition* p = find(label);
    if (!p) return 0x110f;   // ESP_ERR_NVS_PART_NOT_FOUND
    if (p->open) return 0;   // init_partition: already open -> ESP_OK (objdump)
    switch (p->state) {
      case Part::NoFreePages: return ykv::kNvsErrNoFreePages;
      case Part::NewVersion: return ykv::kNvsErrNewVersion;
      case Part::ReadError: return -1;  // ESP_FAIL
      case Part::Good: break;
    }
    p->open = true;
    return 0;
  }
  int32_t erase(const char* label) override {
    Partition* p = find(label);
    if (!p) return 0x110f;
    if (eraseFails) return -1;
    eraseRaw(*p);
    return 0;
  }
  static void eraseRaw(Partition& p) {
    p.state = Part::Good;
    p.open = false;
    p.data.clear();
    ++p.erases;
  }
  // initArduino(), core 3.3.12.
  void arduinoInit() {
    int32_t err = init("nvs");
    if (ykv::nvsUnusableLayout(err)) {
      eraseRaw(parts[0]);  // esp_partition_find_first(DATA, NVS, NULL): the first NVS partition of the table
      init("nvs");
    }
  }
  // Start as the firmware does it: verifyRollbackLater() -> early open of "nvs", initArduino(), then setup():
  // storage::begin() opens "nvs" (erase allowed) and nvs_sec (never erased).
  void start(ykv::EarlyNvs& early, OpenResult& main, OpenResult& sec, bool withEarly = true) {
    if (withEarly) early.open(*this, "nvs", true);
    arduinoInit();
    main = early.take(*this, "nvs", true);
    sec = early.take(*this, "nvs_sec", false);
  }
};

}  // namespace

TEST(nvs_open_healthy_start_is_unchanged) {
  FakeFlash f;
  ykv::EarlyNvs early;
  OpenResult m, s;
  f.start(early, m, s);
  CHECK(m.ok && !m.erased && !m.unusable);
  CHECK_EQ(m.initError, (int32_t)0);
  CHECK(s.ok && !s.erased && !s.unusable);
  CHECK_EQ(f.parts[0].erases + f.parts[1].erases, 0);
  CHECK(f.parts[0].data == "device key + Wi-Fi");
  CHECK(f.parts[1].data == "settings");
  CHECK(!early.pending());
}

TEST(nvs_open_without_early_open_core_erases_secrets) {
  // What 3.6.2 and older did: the core's erase hits nvs_sec, "nvs" stays broken until the firmware erases it.
  FakeFlash f;
  f.parts[1].state = Part::NoFreePages;
  ykv::EarlyNvs early;
  OpenResult m, s;
  f.start(early, m, s, false);
  CHECK_EQ(f.parts[0].erases, 1);
  CHECK(f.parts[0].data.empty());  // device key and Wi-Fi passwords lost, with no record
  CHECK(m.erased && m.ok);
}

TEST(nvs_open_unusable_nvs_is_erased_alone_and_secrets_stay) {
  for (Part bad : {Part::NoFreePages, Part::NewVersion}) {
    FakeFlash f;
    f.parts[1].state = bad;
    ykv::EarlyNvs early;
    OpenResult m, s;
    f.start(early, m, s);
    CHECK_EQ(f.parts[0].erases, 0);
    CHECK(f.parts[0].data == "device key + Wi-Fi");
    CHECK(s.ok && !s.erased);
    CHECK_EQ(f.parts[1].erases, 1);
    CHECK(m.ok && m.erased && !m.unusable);  // storage::begin() logs STORAGE_FAULT source 1, action 1
    CHECK_EQ(m.initError, bad == Part::NoFreePages ? ykv::kNvsErrNoFreePages : ykv::kNvsErrNewVersion);
  }
}

TEST(nvs_open_unusable_secrets_are_kept) {
  FakeFlash f;
  f.parts[0].state = Part::NoFreePages;
  ykv::EarlyNvs early;
  OpenResult m, s;
  f.start(early, m, s);
  CHECK(m.ok && !m.erased);
  CHECK(!s.ok && s.unusable && !s.erased);  // STORAGE_FAULT source 2, action 0; only a factory reset erases it
  CHECK_EQ(s.initError, ykv::kNvsErrNoFreePages);
  CHECK_EQ(f.parts[0].erases, 0);
  CHECK(f.parts[0].data == "device key + Wi-Fi");
}

TEST(nvs_open_other_errors_erase_nothing) {
  FakeFlash f;
  f.parts[1].state = Part::ReadError;
  ykv::EarlyNvs early;
  OpenResult m, s;
  f.start(early, m, s);
  CHECK(!m.ok && !m.erased);
  CHECK_EQ(m.initError, (int32_t)-1);
  CHECK_EQ(f.parts[0].erases + f.parts[1].erases, 0);
  CHECK(s.ok);
}

TEST(nvs_open_early_result_is_taken_once) {
  FakeFlash f;
  f.parts[1].state = Part::NoFreePages;
  ykv::EarlyNvs early;
  early.open(f, "nvs", true);
  CHECK(early.pending());
  OpenResult a = early.take(f, "nvs", true);
  CHECK(a.erased);
  CHECK(!early.pending());
  OpenResult b = early.take(f, "nvs", true);  // a second begin() opens normally: already open, nothing erased
  CHECK(b.ok && !b.erased);
  CHECK_EQ(f.parts[1].erases, 1);
}
