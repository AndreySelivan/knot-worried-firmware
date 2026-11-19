#include <cstring>

#include "core/ota_manifest.h"
#include "test.h"

using namespace yota;

// Fake signature: byte i of the signature = xor of the signed bytes + i + key id.
static void fakeSign(const uint8_t* d, size_t n, uint8_t key, uint8_t sig[64]) {
  uint8_t x = 0;
  for (size_t i = 0; i < n; ++i) x ^= d[i];
  for (int i = 0; i < 64; ++i) sig[i] = (uint8_t)(x + i + key);
}
static int32_t fakeVerify(uint8_t key, const uint8_t* d, size_t n, const uint8_t sig[64], void* ctx) {
  const bool* slots = static_cast<const bool*>(ctx);
  if (!slots[key]) return REJ_KEY;
  uint8_t want[64];
  fakeSign(d, n, key, want);
  return memcmp(want, sig, 64) == 0 ? REJ_NONE : REJ_SIGNATURE;
}

static void make(uint8_t out[kManifestSize], const char* version, uint8_t key = 0, uint8_t flags = 0,
                 const char* project = kProject, uint32_t size = 1200000) {
  Manifest m;
  m.format = kFormat;
  m.keyId = key;
  m.flags = flags;
  strncpy(m.project, project, 16);
  strncpy(m.version, version, 16);
  m.size = size;
  for (int i = 0; i < 32; ++i) m.sha256[i] = (uint8_t)i;
  packManifest(m, out);
  fakeSign(out, kSignedSize, key, out + 96);
}

TEST(ota_version_compare) {
  CHECK_EQ(compareVersions("3.1.0", "3.1.0"), 0);
  CHECK_EQ(compareVersions("3.1.1", "3.1.0"), 1);
  CHECK_EQ(compareVersions("3.2.0", "3.10.0"), -1);  // numbers, not text
  CHECK_EQ(compareVersions("4.0.0", "3.99.99"), 1);
  CHECK_EQ(compareVersions("3.1.0-v4", "3.1.0-v3c"), 1);
  CHECK_EQ(compareVersions("3.1.0-v3c", "3.1.0-v3b"), 1);
  CHECK_EQ(compareVersions("3.1.0", "3.1.0-v3c"), -1);  // no suffix sorts first
}

TEST(ota_manifest_layout_and_parse) {
  uint8_t raw[kManifestSize];
  make(raw, "3.1.1-ota", 1, kFlagAllowDowngrade);
  CHECK(memcmp(raw, "YMFW", 4) == 0);
  CHECK_EQ(raw[4], kFormat);
  CHECK(memcmp(raw + 8, "ym-central", 10) == 0);
  CHECK(memcmp(raw + 24, "3.1.1-ota", 9) == 0);
  CHECK_EQ(raw[40] | raw[41] << 8 | raw[42] << 16, 1200000);
  Manifest m;
  CHECK(parseManifest(raw, m));
  CHECK_EQ(m.keyId, 1);
  CHECK(std::strcmp(m.version, "3.1.1-ota") == 0);
  CHECK_EQ(m.sha256[31], 31);
  raw[4] = 2;
  CHECK(!parseManifest(raw, m));
}

TEST(ota_manifest_checks_in_order) {
  bool slots[2] = {true, false};
  uint8_t raw[kManifestSize];
  Manifest m;
  make(raw, "3.1.1");
  CHECK_EQ(checkManifest(raw, "3.1.0-v4", 0x300000, fakeVerify, slots, m), REJ_NONE);
  make(raw, "3.1.0-v4");
  CHECK_EQ(checkManifest(raw, "3.1.0-v4", 0x300000, fakeVerify, slots, m), REJ_VERSION);
  make(raw, "3.0.0", 0, kFlagAllowDowngrade);  // downgrade allowed by the signed flag
  CHECK_EQ(checkManifest(raw, "3.1.0-v4", 0x300000, fakeVerify, slots, m), REJ_NONE);
  make(raw, "9.0.0", 1);  // slot 1 empty
  CHECK_EQ(checkManifest(raw, "3.1.0", 0x300000, fakeVerify, slots, m), REJ_KEY);
  make(raw, "9.0.0");
  raw[30] ^= 1;  // version changed after signing
  CHECK_EQ(checkManifest(raw, "3.1.0", 0x300000, fakeVerify, slots, m), REJ_SIGNATURE);
  make(raw, "9.0.0", 0, 0, "ym-other-device");
  CHECK_EQ(checkManifest(raw, "3.1.0", 0x300000, fakeVerify, slots, m), REJ_PROJECT);
  make(raw, "9.0.0", 0, 0, kProject, 0x400000);
  CHECK_EQ(checkManifest(raw, "3.1.0", 0x300000, fakeVerify, slots, m), REJ_SIZE);
  make(raw, "9.0.0", 2);
  CHECK_EQ(checkManifest(raw, "3.1.0", 0x300000, fakeVerify, slots, m), REJ_KEY);
  memcpy(raw, "ELF!", 4);
  CHECK_EQ(checkManifest(raw, "3.1.0", 0x300000, fakeVerify, slots, m), REJ_FORMAT);
  CHECK(std::strcmp(rejectText(REJ_HASH), "ok") != 0);
}
