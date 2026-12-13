#include "nvs_open.h"

#include <string.h>

namespace ykv {

OpenResult openNvs(NvsOps& ops, const char* label, bool eraseIfUnusable) {
  OpenResult r;
  int32_t e = ops.init(label);
  r.initError = e;
  if (nvsUnusableLayout(e)) {
    if (!eraseIfUnusable) {
      r.unusable = true;
      return r;
    }
    ops.erase(label);
    r.erased = true;
    e = ops.init(label);
  }
  r.ok = e == 0;
  return r;
}

void EarlyNvs::open(NvsOps& ops, const char* label, bool eraseIfUnusable) {
  r_ = openNvs(ops, label, eraseIfUnusable);
  label_ = label;
}

OpenResult EarlyNvs::take(NvsOps& ops, const char* label, bool eraseIfUnusable) {
  if (label_ && strcmp(label_, label) == 0) {
    label_ = nullptr;
    return r_;
  }
  return openNvs(ops, label, eraseIfUnusable);
}

}  // namespace ykv
