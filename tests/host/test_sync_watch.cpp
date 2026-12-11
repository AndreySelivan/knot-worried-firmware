// t_sync supervision (D114): restart only after the limit with no life mark, never before t_sync started, and not
// while a page upload writes the flash.
#include "test.h"

#include "core/sync_watch.h"

using yhealth::kSyncStallMs;
using yhealth::syncStalled;

TEST(sync_watch_restarts_only_after_limit_without_marks) {
  CHECK_EQ(kSyncStallMs, (uint64_t)15 * 60 * 1000);
  CHECK(!syncStalled(10 * 60 * 60 * 1000ULL, 0, false));  // t_sync never started: nothing to supervise
  uint64_t t = 5000;
  CHECK(!syncStalled(t, t, false));
  CHECK(!syncStalled(t + kSyncStallMs - 1, t, false));
  CHECK(syncStalled(t + kSyncStallMs, t, false));
  CHECK(syncStalled(t + 3 * kSyncStallMs, t, false));
  CHECK(!syncStalled(t + kSyncStallMs, t, true));  // page upload in progress: waits
  CHECK(!syncStalled(t, t + 1000, false));         // mark newer than the supervisor's clock read: not stalled
  CHECK(syncStalled(t + 120000, t, false, 120000));  // prototype limit
}

TEST(sync_watch_slow_download_that_moves_is_not_a_stall) {
  // Blocks every 19 min would stall; a download marking every 20 s (paced sink) never does, for hours.
  uint64_t mark = 1000, now = 1000;
  bool stalled = false;
  for (int i = 0; i < 3 * 60 * 3; ++i) {  // 3 hours in 20 s steps
    now += 20000;
    stalled |= syncStalled(now, mark, false);
    mark = now;
  }
  CHECK(!stalled);
  // Three HTTPS attempts of 20 s each plus a 10 min pause between rounds stay under the limit.
  CHECK(!syncStalled(mark + 3 * 20000 + 10 * 60 * 1000, mark, false));
}
