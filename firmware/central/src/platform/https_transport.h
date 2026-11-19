#pragma once
// HTTPS POST and GET for core/sync_client over esp_http_client. The server certificate is always checked
// against the built-in root certificate bundle (esp_crt_bundle); there is no way to switch it off.
#include <string>

#include "../core/sync_client.h"

class HttpsTransport : public ysync::Transport {
 public:
  // base: "https://host[:port]" without a trailing slash. Anything but https:// is refused.
  bool setBase(const char* base);
  const char* base() const { return base_.c_str(); }
  std::string host() const;  // for the DNS check
  ysync::HttpResult post(const char* path, const char* deviceId, const char* key, const std::string& json) override;
  // Firmware download (update contract v1). A 200 answer to a Range request is skipped up to `from`.
  ysync::FetchResult get(const char* path, const char* deviceId, const char* key, uint32_t from, ysync::ChunkSink sink,
                         void* ctx) override;

  static constexpr int kErrConnect = -1;   // DNS, TCP or TLS (certificate) failure
  static constexpr int kErrWrite = -3;
  static constexpr int kErrRead = -4;
  static constexpr int kErrConfig = -5;

 private:
  std::string base_;
};
