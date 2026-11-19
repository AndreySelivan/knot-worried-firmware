#include "ota_stream.h"

#include <string.h>

namespace yota {

void OtaStream::start(const StreamConfig& c) {
  *this = OtaStream();
  c_ = c;
  active_ = true;
}

void OtaStream::fail(int32_t code) {
  if (reject_) return;
  reject_ = code;
  if (begun_) c_.flash->abort();
  begun_ = false;
  active_ = false;
}

void OtaStream::abort(int32_t code) { fail(code ? code : REJ_INCOMPLETE); }

void OtaStream::startImage() {
  int32_t r = checkManifest(hdr_, c_.running, c_.partitionSize, c_.verify, c_.verifyCtx, m_);
  if (r) {
    fail(r);
    return;
  }
  if (!c_.flash->begin(m_.size)) {
    fail(REJ_WRITE);
    return;
  }
  begun_ = true;
  c_.hash->start();
}

void OtaStream::writeImage(const uint8_t* d, size_t n) {
  if (written_ + n > m_.size) {
    fail(REJ_SIZE);
    return;
  }
  for (size_t i = 0; i < n && headLen_ < kImageHead; ++i) head_[headLen_++] = d[i];
  c_.hash->update(d, n);
  if (!c_.flash->write(d, n)) {
    fail(REJ_WRITE);
    return;
  }
  written_ += (uint32_t)n;
}

int32_t OtaStream::feed(const uint8_t* d, size_t n) {
  if (!active_ || reject_) return reject_;
  received_ += (uint32_t)n;
  if (hdrLen_ < kManifestSize) {
    size_t k = kManifestSize - hdrLen_ < n ? kManifestSize - hdrLen_ : n;
    memcpy(hdr_ + hdrLen_, d, k);
    hdrLen_ += k;
    d += k;
    n -= k;
    if (hdrLen_ == kManifestSize) startImage();
  }
  if (n && !reject_) writeImage(d, n);
  return reject_;
}

int32_t OtaStream::finish() {
  if (reject_) return reject_;
  if (!active_) return REJ_INCOMPLETE;
  if (hdrLen_ < kManifestSize) {
    fail(REJ_FORMAT);
    return reject_;
  }
  if (written_ != m_.size) {
    fail(REJ_INCOMPLETE);
    return reject_;
  }
  uint8_t h[32];
  c_.hash->finish(h);
  if (memcmp(h, m_.sha256, 32) != 0) {
    fail(REJ_HASH);
    return reject_;
  }
  if (headLen_ < kImageHead || !c_.imageOk || !c_.imageOk(head_, headLen_, c_.imageCtx)) {
    fail(REJ_IMAGE);
    return reject_;
  }
  begun_ = false;
  if (!c_.flash->end()) {
    fail(REJ_WRITE);
    return reject_;
  }
  active_ = false;
  return REJ_NONE;
}

}  // namespace yota
