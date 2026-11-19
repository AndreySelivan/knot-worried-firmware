#pragma once
// Signed update file (FIRMWARE_ARCHITECTURE.md section 13, decision D54): 160-byte manifest
// (96 signed bytes + ECDSA P-256 signature r||s) followed by the firmware image. Portable: the
// signature check itself is passed in (device: mbedTLS; tests: a fake).
#include <stddef.h>
#include <stdint.h>

namespace yota {

constexpr size_t kManifestSize = 160;
constexpr size_t kSignedSize = 96;
constexpr uint8_t kFormat = 1;
constexpr uint8_t kFlagAllowDowngrade = 0x01;
constexpr char kProject[] = "ym-central";

// OTA_REJECTED event values.
enum Reject : int32_t {
  REJ_NONE = 0,
  REJ_FORMAT = 1,     // not a manifest of a known format
  REJ_PROJECT = 2,    // made for another device type
  REJ_KEY = 3,        // key slot empty or unknown
  REJ_SIGNATURE = 4,  // signature does not match
  REJ_SIZE = 5,       // image does not fit the partition / empty
  REJ_VERSION = 6,    // not newer than the running firmware
  REJ_HASH = 7,       // image differs from the signed SHA-256
  REJ_WRITE = 8,      // flash write failed
  REJ_IMAGE = 9,      // not an ESP32 application image
  REJ_INCOMPLETE = 10,  // upload ended early
  REJ_BUSY = 11,
  REJ_OFFER = 12,     // download differs from what the server announced (version, size or sha256), D89
};
const char* rejectText(int32_t code);

struct Manifest {
  uint8_t format = 0, keyId = 0, flags = 0;
  char project[17] = {};
  char version[17] = {};
  uint32_t size = 0;
  uint16_t minHw = 0;
  uint8_t sha256[32] = {};
  uint8_t signature[64] = {};
};

bool parseManifest(const uint8_t in[kManifestSize], Manifest& m);  // false: bad magic or format
#ifdef YM_HOST_TEST
// Builds the 160 bytes (host tests only); the signature field is copied from m.
void packManifest(const Manifest& m, uint8_t out[kManifestSize]);
#endif

// -1, 0, 1. "MAJOR.MINOR.PATCH[-suffix]"; equal numbers compare the suffixes as text, no suffix first.
int compareVersions(const char* a, const char* b);

// verify(keyId, signedBytes, signature): REJ_NONE if the signature over the 96 signed bytes is valid,
// REJ_KEY if that key slot is empty, REJ_SIGNATURE otherwise.
using VerifyFn = int32_t (*)(uint8_t keyId, const uint8_t* signedBytes, size_t len, const uint8_t sig[64], void* ctx);

// All checks before anything is written. Returns REJ_NONE when the image may be written.
int32_t checkManifest(const uint8_t raw[kManifestSize], const char* runningVersion, uint32_t partitionSize,
                      VerifyFn verify, void* ctx, Manifest& out);

}  // namespace yota
