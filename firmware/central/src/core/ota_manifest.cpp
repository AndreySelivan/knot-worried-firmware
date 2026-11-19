#include "ota_manifest.h"

#include <stdlib.h>
#include <string.h>

#include "log_types.h"

namespace yota {

const char* rejectText(int32_t code) {
  switch (code) {
    case REJ_FORMAT: return "not a Yacht Monitor update file";
    case REJ_PROJECT: return "update file is for another device";
    case REJ_KEY: return "update file signed with an unknown key";
    case REJ_SIGNATURE: return "signature check failed";
    case REJ_SIZE: return "image size is wrong for this device";
    case REJ_VERSION: return "not newer than the installed firmware";
    case REJ_HASH: return "image does not match its signature (corrupted upload?)";
    case REJ_WRITE: return "writing to flash failed";
    case REJ_IMAGE: return "not a valid firmware image";
    case REJ_INCOMPLETE: return "upload ended early";
    case REJ_BUSY: return "another update is running";
    case REJ_OFFER: return "file differs from what the server announced";
    default: return "ok";
  }
}

bool parseManifest(const uint8_t in[kManifestSize], Manifest& m) {
  if (memcmp(in, "YMFW", 4) != 0) return false;
  m = Manifest();
  m.format = in[4];
  m.keyId = in[5];
  m.flags = in[6];
  memcpy(m.project, in + 8, 16);
  memcpy(m.version, in + 24, 16);
  m.size = ylog::getU32(in + 40);
  m.minHw = ylog::getU16(in + 44);
  memcpy(m.sha256, in + 48, 32);
  memcpy(m.signature, in + 96, 64);
  return m.format == kFormat;
}

#ifdef YM_HOST_TEST  // tests build manifests; tools/sign_firmware.py does it for real images
void packManifest(const Manifest& m, uint8_t o[kManifestSize]) {
  memset(o, 0, kManifestSize);
  memcpy(o, "YMFW", 4);
  o[4] = m.format;
  o[5] = m.keyId;
  o[6] = m.flags;
  memcpy(o + 8, m.project, strnlen(m.project, 16));
  memcpy(o + 24, m.version, strnlen(m.version, 16));
  ylog::putU32(o + 40, m.size);
  ylog::putU16(o + 44, m.minHw);
  memcpy(o + 48, m.sha256, 32);
  memcpy(o + 96, m.signature, 64);
}
#endif

static const char* parseNum(const char* p, long& v) {
  char* end = nullptr;
  v = strtol(p, &end, 10);
  return end == p ? nullptr : end;
}

static void split(const char* s, long n[3], const char*& suffix) {
  n[0] = n[1] = n[2] = 0;
  suffix = "";
  const char* p = s;
  for (int i = 0; i < 3 && p; ++i) {
    p = parseNum(p, n[i]);
    if (p && *p == '.') ++p;
  }
  if (p && *p == '-') suffix = p + 1;
}

int compareVersions(const char* a, const char* b) {
  long na[3], nb[3];
  const char *sa, *sb;
  split(a, na, sa);
  split(b, nb, sb);
  for (int i = 0; i < 3; ++i)
    if (na[i] != nb[i]) return na[i] < nb[i] ? -1 : 1;
  int c = strcmp(sa, sb);
  return c < 0 ? -1 : c > 0 ? 1 : 0;
}

int32_t checkManifest(const uint8_t raw[kManifestSize], const char* runningVersion, uint32_t partitionSize,
                      VerifyFn verify, void* ctx, Manifest& m) {
  if (!parseManifest(raw, m)) return REJ_FORMAT;
  if (strncmp(m.project, kProject, 16) != 0) return REJ_PROJECT;
  if (m.keyId > 1) return REJ_KEY;
  if (int32_t r = verify(m.keyId, raw, kSignedSize, m.signature, ctx)) return r;
  if (m.size < 1024 || m.size > partitionSize) return REJ_SIZE;
  if (!(m.flags & kFlagAllowDowngrade) && compareVersions(m.version, runningVersion) <= 0) return REJ_VERSION;
  return REJ_NONE;
}

}  // namespace yota
