#include "https_transport.h"

#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <stdio.h>
#include <string.h>

namespace {

constexpr int kTimeoutMs = 20000;
constexpr size_t kMaxAnswer = 2048;  // our answers are small JSON objects

}  // namespace

bool HttpsTransport::setBase(const char* base) {
  if (!base || strncmp(base, "https://", 8) != 0 || strlen(base) < 12 || strlen(base) > 120) return false;
  base_ = base;
  while (!base_.empty() && base_.back() == '/') base_.pop_back();
  return true;
}

std::string HttpsTransport::host() const {
  if (base_.size() < 8) return "";
  std::string h = base_.substr(8);
  size_t end = h.find_first_of(":/");
  return end == std::string::npos ? h : h.substr(0, end);
}

ysync::HttpResult HttpsTransport::post(const char* path, const char* deviceId, const char* key, const std::string& json) {
  ysync::HttpResult r;
  if (base_.empty()) {
    r.status = kErrConfig;
    return r;
  }
  std::string url = base_ + path;
  esp_http_client_config_t c = {};
  c.url = url.c_str();
  c.method = HTTP_METHOD_POST;
  c.timeout_ms = kTimeoutMs;
  c.transport_type = HTTP_TRANSPORT_OVER_SSL;
  c.crt_bundle_attach = esp_crt_bundle_attach;  // certificate check: always on
  c.buffer_size = 1024;
  c.buffer_size_tx = 1024;
  c.disable_auto_redirect = true;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (!h) {
    r.status = kErrConfig;
    return r;
  }
  esp_http_client_set_header(h, "Content-Type", "application/json");
  esp_http_client_set_header(h, "User-Agent", "yacht-monitor-central");
  if (deviceId && deviceId[0]) esp_http_client_set_header(h, "X-Device-Id", deviceId);
  if (key && key[0]) esp_http_client_set_header(h, "X-Device-Key", key);
  if (esp_http_client_open(h, (int)json.size()) != ESP_OK) {
    r.status = kErrConnect;
  } else {
    size_t done = 0;
    while (done < json.size()) {
      int w = esp_http_client_write(h, json.data() + done, (int)(json.size() - done));
      if (w <= 0) break;
      done += (size_t)w;
    }
    if (done != json.size()) {
      r.status = kErrWrite;
    } else if (esp_http_client_fetch_headers(h) < 0) {
      r.status = kErrRead;
    } else {
      r.status = esp_http_client_get_status_code(h);
      char buf[256];
      int n;
      while (r.body.size() < kMaxAnswer && (n = esp_http_client_read(h, buf, sizeof(buf))) > 0)
        r.body.append(buf, (size_t)n);
    }
  }
  esp_http_client_close(h);
  esp_http_client_cleanup(h);  // also frees the header copy holding the key
  return r;
}

ysync::FetchResult HttpsTransport::get(const char* path, const char* deviceId, const char* key, uint32_t from,
                                       ysync::ChunkSink sink, void* ctx) {
  ysync::FetchResult r;
  if (base_.empty() || !sink) {
    r.status = kErrConfig;
    return r;
  }
  std::string url = base_ + path;
  esp_http_client_config_t c = {};
  c.url = url.c_str();
  c.method = HTTP_METHOD_GET;
  c.timeout_ms = kTimeoutMs;
  c.transport_type = HTTP_TRANSPORT_OVER_SSL;
  c.crt_bundle_attach = esp_crt_bundle_attach;  // certificate check: always on
  c.buffer_size = 2048;
  c.buffer_size_tx = 1024;
  c.disable_auto_redirect = true;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (!h) {
    r.status = kErrConfig;
    return r;
  }
  esp_http_client_set_header(h, "User-Agent", "yacht-monitor-central");
  esp_http_client_set_header(h, "Accept", "application/octet-stream");
  if (deviceId && deviceId[0]) esp_http_client_set_header(h, "X-Device-Id", deviceId);
  if (key && key[0]) esp_http_client_set_header(h, "X-Device-Key", key);
  char range[32];
  if (from) {
    snprintf(range, sizeof(range), "bytes=%lu-", (unsigned long)from);
    esp_http_client_set_header(h, "Range", range);
  }
  if (esp_http_client_open(h, 0) != ESP_OK) {
    r.status = kErrConnect;
  } else if (esp_http_client_fetch_headers(h) < 0) {
    r.status = kErrRead;
  } else {
    r.status = esp_http_client_get_status_code(h);
    if (r.status == 200 || r.status == 206) {
      uint32_t skip = r.status == 200 ? from : 0;  // the server ignored the Range: drop what we already have
      uint8_t buf[1024];
      int n = 0;
      bool stopped = false;
      while ((n = esp_http_client_read(h, (char*)buf, sizeof(buf))) > 0) {
        const uint8_t* p = buf;
        size_t m = (size_t)n;
        if (skip) {
          size_t k = skip < m ? skip : m;
          skip -= (uint32_t)k;
          p += k;
          m -= k;
        }
        if (!m) continue;
        r.bytes += (uint32_t)m;
        if (!sink(p, m, ctx)) {
          stopped = true;
          break;
        }
      }
      r.complete = !stopped && n == 0 && skip == 0 && esp_http_client_is_complete_data_received(h);
    }
  }
  esp_http_client_close(h);
  esp_http_client_cleanup(h);  // also frees the header copy holding the key
  return r;
}
