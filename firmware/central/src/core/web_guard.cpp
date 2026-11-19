#include "web_guard.h"

#include <string.h>

namespace yweb {
namespace {

// Lower-cases host[:port] into out and drops a ":80" port. False if it does not fit or is empty.
bool normHost(const char* in, size_t n, char* out, size_t cap) {
  if (!n || n >= cap) return false;
  for (size_t i = 0; i < n; ++i) {
    char c = in[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c == ' ' || c == '/' || c == '\t') return false;
    out[i] = c;
  }
  out[n] = 0;
  if (n > 3 && strcmp(out + n - 3, ":80") == 0) out[n - 3] = 0;
  return out[0] != 0;
}

}  // namespace

Guard check(const char* host, const char* origin, const char* page, const char* localIp) {
  char h[72], o[72];
  if (!host || !localIp || !localIp[0] || !normHost(host, strlen(host), h, sizeof(h)) || strcmp(h, localIp) != 0)
    return Guard::BadHost;
  if (origin && origin[0]) {
    const char* p = "http://";
    size_t pl = strlen(p);
    if (strncmp(origin, p, pl) != 0) return Guard::BadOrigin;  // "null", https://, other schemes
    if (!normHost(origin + pl, strlen(origin + pl), o, sizeof(o)) || strcmp(o, h) != 0) return Guard::BadOrigin;
  }
  if (!page || strcmp(page, kPageHeaderValue) != 0) return Guard::NoPageHeader;
  return Guard::Ok;
}

const char* guardText(Guard g) {
  switch (g) {
    case Guard::Ok: return "ok";
    case Guard::BadHost: return "Forbidden: open the unit's page by its IP address.";
    case Guard::BadOrigin: return "Forbidden: request from another site.";
    case Guard::NoPageHeader: return "Forbidden: only the unit's own page can change settings.";
  }
  return "Forbidden.";
}

}  // namespace yweb
