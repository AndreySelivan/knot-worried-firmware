#include "core/cred_store.h"
#include "core/log_query.h"
#include "core/log_types.h"
#include "core/settings.h"
#include "core/wifi_store.h"
#include "mem_kv_store.h"
#include "test.h"

using namespace ylog;

static LogRecord rec(uint16_t boot, uint32_t utc, uint32_t up, uint8_t trust = 2) {
  LogRecord r;
  r.bootId = boot;
  r.utc = utc;
  r.uptimeS = up;
  r.flags = (uint8_t)(trust << LF_TRUST_SHIFT);
  return r;
}

TEST(log_query_anchor_restores_time_of_its_boot) {
  AnchorIndex a;
  a.add(7, 1794000000, 2);
  a.add(7, 1794000500, 2);  // later correction in the same boot: the first one stays
  a.add(3, 1700000000, 1);
  CHECK_EQ(a.size(), (size_t)2);
  RecordTime t = recordTime(rec(7, 0, 5, 0), a);
  CHECK(t.restored);
  CHECK_EQ(t.utc, 1794000005u);
  CHECK_EQ(t.trust, 2);
  t = recordTime(rec(3, 0, 10, 0), a);
  CHECK_EQ(t.utc, 1700000010u);
  CHECK_EQ(t.trust, 1);
  t = recordTime(rec(9, 0, 10, 0), a);  // boot without time
  CHECK_EQ(t.utc, 0u);
  CHECK(!t.restored);
  t = recordTime(rec(9, 1800000000, 10, 1), a);  // written with time
  CHECK(!t.restored);
  CHECK_EQ(t.utc, 1800000000u);
  CHECK_EQ(t.trust, 1);
}

TEST(log_query_anchor_index_is_bounded) {
  AnchorIndex a;
  for (uint32_t b = 0; b < AnchorIndex::kMaxBoots + 10; ++b) a.add((uint16_t)b, b, 2);
  CHECK_EQ(a.size(), AnchorIndex::kMaxBoots);
  uint32_t off;
  uint8_t tr;
  CHECK(!a.find(0, off, tr));  // oldest boots dropped
  CHECK(a.find((uint16_t)(AnchorIndex::kMaxBoots + 9), off, tr));
}

TEST(log_query_bytes_last_24h) {
  ByteWindow w;
  const uint64_t H = 3600000;
  w.update(0, 0);
  CHECK_EQ(w.last24h(500), 500u);  // since boot
  for (uint64_t h = 1; h <= 30; ++h) w.update(h * H, (uint32_t)(h * 1000));
  CHECK(w.full());
  // Now in hour 30, total 30000; snapshot of hour 6 is 6000: 24 h written = 24000 (+ this hour).
  CHECK_EQ(w.last24h(30500), 24500u);
}

TEST(wifi_store_set_priority_keeps_password) {
  MemKvStore kv, sec;
  ysettings::Settings s(kv);
  s.begin();
  ycred::CredStore c(sec);
  c.begin();
  ywifi::WifiStore st(s, c);
  uint8_t slot = 0;
  CHECK(st.add("Marina", "secret123", 10, false, &slot) == ywifi::AddResult::Added);
  CHECK(st.setPriority(slot, 3));
  ysettings::WifiSlot w;
  CHECK(st.get(slot, w) && w.priority == 3);
  char p[65];
  CHECK(st.password(slot, p, sizeof(p)) && std::string(p) == "secret123");
  CHECK(!st.setPriority(5, 1));
}
