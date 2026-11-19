#pragma once
// Streaming writer for a signed update file (FIRMWARE_ARCHITECTURE.md section 13): the 160-byte manifest is checked
// before anything is written, the image goes to flash as it arrives, SHA-256 on the fly, image check at the end.
// One pipeline for the page upload and the download from the server (D89). Portable: flash, hash and the checks
// that need the device are interfaces (host tests fake them).
#include <stddef.h>
#include <stdint.h>

#include "ota_manifest.h"

namespace yota {

class FlashSink {
 public:
  virtual ~FlashSink() = default;
  virtual bool begin(uint32_t imageSize) = 0;  // erase / prepare the spare OTA partition
  virtual bool write(const uint8_t* d, size_t n) = 0;
  virtual bool end() = 0;                      // validate and make it the boot partition
  virtual void abort() = 0;
};

class Hasher {
 public:
  virtual ~Hasher() = default;
  virtual void start() = 0;
  virtual void update(const uint8_t* d, size_t n) = 0;
  virtual void finish(uint8_t out[32]) = 0;
};

constexpr size_t kImageHead = 112;  // ESP32 image header + app descriptor up to project_name
// true if the first kImageHead bytes are an application image of this device (device: ESP-IDF descriptor).
using ImageCheckFn = bool (*)(const uint8_t* head, size_t len, void* ctx);

struct StreamConfig {
  const char* running = "";       // version of the running firmware
  uint32_t partitionSize = 0;     // spare OTA partition
  VerifyFn verify = nullptr;
  void* verifyCtx = nullptr;
  ImageCheckFn imageOk = nullptr;
  void* imageCtx = nullptr;
  FlashSink* flash = nullptr;
  Hasher* hash = nullptr;
};

class OtaStream {
 public:
  void start(const StreamConfig& c);
  // Bytes of the file in order. Returns the reject code (sticky; REJ_NONE while all is well).
  int32_t feed(const uint8_t* d, size_t n);
  // End of the file: REJ_NONE = image written and set as the boot partition.
  int32_t finish();
  // Stop from outside (condition lost, connection broken): flash write abandoned. code stays as the reject.
  void abort(int32_t code);

  bool active() const { return active_; }
  int32_t reject() const { return reject_; }
  bool manifestDone() const { return hdrLen_ == kManifestSize && !reject_; }
  const Manifest& manifest() const { return m_; }
  uint32_t received() const { return received_; }  // file bytes fed so far
  uint32_t written() const { return written_; }

 private:
  void fail(int32_t code);
  void startImage();
  void writeImage(const uint8_t* d, size_t n);

  StreamConfig c_;
  bool active_ = false;
  int32_t reject_ = REJ_NONE;
  uint8_t hdr_[kManifestSize] = {};
  size_t hdrLen_ = 0;
  Manifest m_;
  bool begun_ = false;
  uint32_t written_ = 0, received_ = 0;
  uint8_t head_[kImageHead] = {};
  size_t headLen_ = 0;
};

}  // namespace yota
