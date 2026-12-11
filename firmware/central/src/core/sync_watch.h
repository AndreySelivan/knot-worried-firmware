#pragma once
// Supervision of t_sync (D114): the task is not on the task watchdog (one HTTPS request may take ~20 s, a firmware
// download minutes), so it marks each loop pass and each received download block; the supervisor restarts the
// central when no mark came for limitMs. Portable (host tests).
#include <stdint.h>

namespace yhealth {

constexpr uint64_t kSyncStallMs = 15ULL * 60 * 1000;  // far above any request (3 x 20 s), DNS or pause

// lastAliveMs: esp_timer ms of the last mark, 0 = not started yet. busy: a page upload writes the flash now
// (the restart waits for it).
inline bool syncStalled(uint64_t nowMs, uint64_t lastAliveMs, bool busy, uint64_t limitMs = kSyncStallMs) {
  return !busy && lastAliveMs != 0 && nowMs > lastAliveMs && nowMs - lastAliveMs >= limitMs;
}

}  // namespace yhealth
