// M2a: saved networks, network choice, AP subnet, AP policy, connection state machine.
#include <cstring>
#include <string>
#include <vector>

#include "core/cred_store.h"
#include "core/settings.h"
#include "core/wifi_logic.h"
#include "core/wifi_store.h"
#include "mem_kv_store.h"
#include "test.h"

using namespace ywifi;
using ysettings::Key;
using ysettings::Settings;
using ysettings::WifiSlot;

namespace {

struct StoreRig {
  MemKvStore mainKv, secKv;
  Settings settings{mainKv};
  ycred::CredStore creds{secKv};
  WifiStore store{settings, creds};
  StoreRig() {
    settings.begin();
    creds.begin();
  }
};

SavedNet saved(uint8_t slot, const char* ssid, uint8_t prio, uint8_t extraFlags = 0) {
  SavedNet s = {};
  s.slot = slot;
  s.priority = prio;
  s.flags = WifiSlot::kEnabled | extraFlags;
  strncpy(s.ssid, ssid, 32);
  return s;
}

ScanNet seen(const char* ssid, int8_t rssi, uint8_t lastBssidByte = 1, uint8_t ch = 6) {
  ScanNet r = {};
  strncpy(r.ssid, ssid, 32);
  r.rssi = rssi;
  r.bssid[5] = lastBssidByte;
  r.channel = ch;
  return r;
}

uint32_t ip(int a, int b, int c, int d) { return (uint32_t)a << 24 | (uint32_t)b << 16 | (uint32_t)c << 8 | (uint32_t)d; }

struct FakeDriver : WifiDriver {
  std::vector<std::string> actions;
  std::vector<uint8_t> connects;
  void startScan() override { actions.push_back("scan"); }
  void connect(const Candidate& c) override {
    actions.push_back("connect " + std::to_string(c.slot));
    connects.push_back(c.slot);
  }
  void disconnect() override { actions.push_back("disconnect"); }
  std::string last() const { return actions.empty() ? "" : actions.back(); }
};

const uint64_t MIN = 60000;

}  // namespace

// ---------- WifiStore ----------

TEST(wifi_store_add_keeps_password_out_of_the_slot) {
  StoreRig r;
  uint8_t slot = 99;
  CHECK(r.store.add("Marina", "harbour-pass", 5, false, &slot) == AddResult::Added);
  CHECK_EQ((int)slot, 0);
  WifiSlot w;
  CHECK(r.store.get(0, w));
  CHECK(std::strcmp(w.ssid, "Marina") == 0);
  CHECK_EQ((int)w.priority, 5);
  CHECK(w.flags & WifiSlot::kPasswordSet);
  // The password is only in the secrets store, never in the main NVS.
  for (auto& it : r.mainKv.items) {
    std::string bytes(it.second.bytes.begin(), it.second.bytes.end());
    CHECK(bytes.find("harbour-pass") == std::string::npos);
  }
  char p[65];
  CHECK(r.store.password(0, p, sizeof(p)));
  CHECK(std::strcmp(p, "harbour-pass") == 0);
}

TEST(wifi_store_same_ssid_updates_and_open_network) {
  StoreRig r;
  r.store.add("Marina", "harbour-pass", 5, false);
  uint8_t slot = 99;
  CHECK(r.store.add("Marina", "", 2, false, &slot) == AddResult::Updated);
  CHECK_EQ((int)slot, 0);
  CHECK_EQ((int)r.store.count(), 1);
  WifiSlot w;
  r.store.get(0, w);
  CHECK(!(w.flags & WifiSlot::kPasswordSet));
  CHECK_EQ((int)w.priority, 2);
  char p[65] = "x";
  CHECK(r.store.password(0, p, sizeof(p)));
  CHECK_EQ((int)p[0], 0);
  CHECK(!r.creds.isSet(ycred::wifiPass(0)));
}

TEST(wifi_store_validation_and_full) {
  StoreRig r;
  CHECK(r.store.add("", "12345678", 0, false) == AddResult::Invalid);
  CHECK(r.store.add("123456789012345678901234567890123", "12345678", 0, false) == AddResult::Invalid);  // 33
  CHECK(r.store.add("Net", "short", 0, false) == AddResult::Invalid);
  std::string longPass(64, 'a');
  CHECK(r.store.add("Net", longPass.c_str(), 0, false) == AddResult::Invalid);
  for (int i = 0; i < 20; ++i) {
    std::string name = "Net" + std::to_string(i);
    CHECK(r.store.add(name.c_str(), "12345678", 10, false) == AddResult::Added);
  }
  CHECK(r.store.add("Net20", "12345678", 10, false) == AddResult::Full);
  CHECK(r.store.add("Net7", "abcdefgh", 1, false) == AddResult::Updated);  // update still works when full
  CHECK_EQ((int)r.store.count(), 20);
}

TEST(wifi_store_remove_reuses_slot_and_clears_last) {
  StoreRig r;
  r.store.add("A", "12345678", 10, false);
  r.store.add("B", "12345678", 10, false);
  r.store.add("C", "12345678", 10, false);
  CHECK(r.store.noteConnected(1, -55, 1800000000u));
  CHECK_EQ((int)r.store.last(), 1);
  CHECK(r.store.remove(1));
  CHECK_EQ((int)r.store.last(), (int)kNoSlot);
  CHECK(!r.creds.isSet(ycred::wifiPass(1)));
  CHECK(!r.store.remove(1));
  uint8_t slot = 99;
  r.store.add("D", "12345678", 10, false, &slot);
  CHECK_EQ((int)slot, 1);  // first free slot
  SavedNet list[kSlots];
  size_t n = r.store.loadSaved(list, kSlots);
  CHECK_EQ((int)n, 3);
  CHECK(std::strcmp(list[1].ssid, "D") == 0);
}

TEST(wifi_store_note_connected_and_forget_all) {
  StoreRig r;
  r.store.add("A", "12345678", 10, false);
  CHECK(r.store.noteConnected(0, -61, 0));
  WifiSlot w;
  r.store.get(0, w);
  CHECK_EQ((int)w.lastRssi, -61);
  CHECK_EQ(w.lastOkUtc, 0u);  // unknown time is not written
  r.store.noteConnected(0, -60, 1800000000u);
  r.store.get(0, w);
  CHECK_EQ(w.lastOkUtc, 1800000000u);
}

// ---------- selection ----------

TEST(wifi_select_priority_then_rssi) {
  SavedNet s[] = {saved(0, "Home", 10), saved(1, "Marina", 0), saved(2, "Phone", 10), saved(3, "Away", 0)};
  ScanNet r[] = {seen("Home", -40), seen("Marina", -85), seen("Phone", -60), seen("Other", -30)};
  Candidate c[kMaxCandidates];
  size_t n = selectCandidates(s, 4, r, 4, c, kMaxCandidates);
  CHECK_EQ((int)n, 3);                 // "Away" not in range, "Other" not saved
  CHECK_EQ((int)c[0].slot, 1);         // priority 0 wins even when weak
  CHECK_EQ((int)c[1].slot, 0);         // same priority: stronger first
  CHECK_EQ((int)c[2].slot, 2);
  CHECK_EQ((int)c[0].rssi, -85);
  CHECK_EQ((int)c[0].channel, 6);
}

TEST(wifi_select_strongest_ap_and_bssid_binding) {
  SavedNet s[] = {saved(0, "Mesh", 10), saved(1, "Bound", 10)};
  s[1].bssid[5] = 7;
  ScanNet r[] = {seen("Mesh", -70, 1), seen("Mesh", -50, 2), seen("Bound", -40, 3), seen("Bound", -80, 7)};
  Candidate c[kMaxCandidates];
  size_t n = selectCandidates(s, 2, r, 4, c, kMaxCandidates);
  CHECK_EQ((int)n, 2);
  CHECK_EQ((int)c[0].slot, 0);
  CHECK_EQ((int)c[0].bssid[5], 2);   // strongest access point of the mesh
  CHECK_EQ((int)c[1].slot, 1);
  CHECK_EQ((int)c[1].bssid[5], 7);   // only the bound access point
  CHECK_EQ((int)c[1].rssi, -80);
}

TEST(wifi_select_hidden_tried_blind_last_and_disabled_skipped) {
  SavedNet s[] = {saved(0, "Secret", 0, WifiSlot::kHidden), saved(1, "Visible", 20), saved(2, "Off", 0)};
  s[2].flags = 0;  // disabled
  ScanNet r[] = {seen("Visible", -70), seen("Off", -30)};
  Candidate c[kMaxCandidates];
  size_t n = selectCandidates(s, 3, r, 2, c, kMaxCandidates);
  CHECK_EQ((int)n, 2);
  CHECK_EQ((int)c[0].slot, 1);
  CHECK_EQ((int)c[1].slot, 0);
  CHECK(!c[1].seen);
  CHECK_EQ((int)c[1].rssi, -127);
}

// ---------- subnet ----------

TEST(wifi_subnet_overlap_math) {
  CHECK(subnetsOverlap(ip(192, 168, 77, 1), 0xFFFFFF00u, ip(192, 168, 77, 200), 0xFFFFFF00u));
  CHECK(!subnetsOverlap(ip(192, 168, 77, 1), 0xFFFFFF00u, ip(192, 168, 78, 1), 0xFFFFFF00u));
  CHECK(subnetsOverlap(ip(192, 168, 77, 1), 0xFFFFFF00u, ip(192, 168, 1, 5), 0xFFFF0000u));  // /16 covers it
  CHECK(subnetsOverlap(ip(10, 177, 77, 1), 0xFFFFFF00u, ip(10, 0, 0, 9), 0xFF000000u));
}

TEST(wifi_subnet_choice) {
  CHECK_EQ((int)chooseApSubnet(false, 0, 0), 0);
  CHECK_EQ((int)chooseApSubnet(true, ip(192, 168, 10, 141), 0xFFFFFF00u), 0);
  CHECK_EQ((int)chooseApSubnet(true, ip(192, 168, 77, 20), 0xFFFFFF00u), 1);
  CHECK_EQ((int)chooseApSubnet(true, ip(192, 168, 1, 20), 0xFFFF0000u), 2);
  CHECK_EQ((int)chooseApSubnet(true, ip(10, 1, 1, 1), 0xFF000000u), 0);
  CHECK_EQ((int)chooseApSubnet(true, ip(192, 0, 0, 1), 0xFF000000u), 2);
  CHECK_EQ((int)chooseApSubnet(true, ip(10, 0, 0, 1), 0x80000000u), 0);  // covers all three: keep default
}

// ---------- AP policy ----------

TEST(wifi_ap_on_when_needed_off_after_idle) {
  ApPolicy p;
  p.configure(15);
  ApDecision d = p.update(0, false, 0, false);
  CHECK(!d.change && !d.on);           // trying networks: no AP yet
  d = p.update(1000, false, 0, true);  // nothing connected
  CHECK(d.change && d.on);
  d = p.update(100 * MIN, false, 0, true);
  CHECK(!d.change);                    // never off without a station
  p.update(100 * MIN, true, 0, false);  // station connects: idle timer starts now
  d = p.update(114 * MIN, true, 0, false);
  CHECK(!d.change);
  d = p.update(115 * MIN, true, 0, false);
  CHECK(d.change && !d.on);
  CHECK_EQ(d.offReason, AP_OFF_IDLE);
}

TEST(wifi_ap_clients_keep_it_on) {
  ApPolicy p;
  p.configure(15);
  p.request(ApRequest::On, true, 0);
  CHECK(p.update(0, true, 0, false).on);
  p.update(10 * MIN, true, 1, false);  // a phone is connected
  CHECK(!p.update(24 * MIN, true, 0, false).change);
  CHECK(p.update(25 * MIN, true, 0, false).change);
}

TEST(wifi_ap_user_requests_and_refusals) {
  ApPolicy p;
  p.configure(15);
  CHECK(p.request(ApRequest::On, false, 0) == ApRefusal::None);
  CHECK(p.wantOn());
  CHECK(p.request(ApRequest::Off, false, 0) == ApRefusal::NoStation);
  CHECK(p.wantOn());
  CHECK(p.request(ApRequest::Off, true, 0) == ApRefusal::None);
  CHECK(!p.wantOn());
  ApDecision d = p.update(0, true, 0, false);
  CHECK(d.change && !d.on);
  CHECK_EQ(d.offReason, AP_OFF_USER);
}

TEST(wifi_ap_button_again_restarts_idle_period) {
  ApPolicy p;
  p.configure(15);
  p.request(ApRequest::On, true, 0);
  p.update(0, true, 0, false);
  CHECK_EQ(p.secondsToOff(10 * MIN, true), 5 * 60);
  p.request(ApRequest::On, true, 10 * MIN);  // BOOT pressed again
  CHECK_EQ(p.secondsToOff(10 * MIN, true), 15 * 60);
  CHECK(!p.update(24 * MIN, true, 0, false).change);
  CHECK(p.update(25 * MIN, true, 0, false).change);
}

TEST(wifi_ap_seconds_to_off) {
  ApPolicy p;
  p.configure(15);
  CHECK_EQ(p.secondsToOff(0, true), -1);  // off
  p.request(ApRequest::On, true, 0);
  p.update(0, true, 0, false);
  CHECK_EQ(p.secondsToOff(5 * MIN, true), 10 * 60);
  p.update(20 * MIN, true, 1, false);
  CHECK_EQ(p.secondsToOff(20 * MIN, true), 15 * 60);  // client was there: period restarts
  CHECK_EQ(p.secondsToOff(20 * MIN, false), -1);
  CHECK_EQ(p.secondsToOff(99 * MIN, true), 0);
}

// ---------- state machine ----------

TEST(wifi_fsm_no_networks_is_idle_and_needs_setup) {
  FakeDriver d;
  WifiFsm f(d);
  f.begin(nullptr, 0, kNoSlot, 0);
  CHECK(f.state() == NetState::Idle);
  CHECK(f.needSetup());
  CHECK(d.actions.empty());
  f.tick(10 * MIN);
  CHECK(d.actions.empty());
}

TEST(wifi_fsm_boot_tries_last_network_8s_then_scans) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10), saved(3, "B", 10)};
  f.begin(s, 2, 3, 0);
  CHECK(f.state() == NetState::BootLast);
  CHECK(d.last() == std::string("connect 3"));
  CHECK(!f.needSetup());
  f.tick(7999);
  CHECK(f.state() == NetState::BootLast);
  f.tick(8000);
  CHECK(f.state() == NetState::Scanning);
  CHECK(d.last() == std::string("scan"));
}

TEST(wifi_fsm_boot_last_success) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10)};
  f.begin(s, 1, 0, 0);
  f.onConnected(2000);
  CHECK(f.state() == NetState::Connected);
  CHECK_EQ((int)f.current().slot, 0);
}

TEST(wifi_fsm_round_tries_candidates_10s_each_then_waits_and_rescans) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10), saved(1, "B", 0), saved(2, "C", 5)};
  f.begin(s, 3, kNoSlot, 0);
  CHECK(f.state() == NetState::Scanning);
  ScanNet r[] = {seen("A", -50), seen("B", -80), seen("C", -60)};
  f.onScanDone(r, 3, 1000);
  CHECK(d.last() == std::string("connect 1"));
  f.tick(10999);
  CHECK(d.last() == std::string("connect 1"));
  f.tick(11000);
  CHECK(d.last() == std::string("connect 2"));
  f.onAttemptFailed(12000);  // wrong password: next one at once
  CHECK(d.last() == std::string("connect 0"));
  f.tick(22000);
  CHECK(f.state() == NetState::Waiting);
  CHECK(f.needSetup());
  f.tick(22000 + MIN - 1);
  CHECK(f.state() == NetState::Waiting);
  f.tick(22000 + MIN);
  CHECK(f.state() == NetState::Scanning);
}

TEST(wifi_fsm_empty_scan_and_scan_timeout_wait) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10)};
  f.begin(s, 1, kNoSlot, 0);
  ScanNet r[] = {seen("Other", -50)};
  f.onScanDone(r, 1, 1000);
  CHECK(f.state() == NetState::Waiting);
  f.tick(1000 + MIN);
  CHECK(f.state() == NetState::Scanning);
  f.tick(1000 + MIN + 15000);  // driver never reported
  CHECK(f.state() == NetState::Waiting);
}

TEST(wifi_fsm_loss_three_quick_retries_then_scan) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10)};
  f.begin(s, 1, 0, 0);
  f.onConnected(1000);
  d.connects.clear();
  f.onLinkLost(5000);
  CHECK(f.state() == NetState::Retrying);
  CHECK_EQ((int)f.retries(), 1);
  f.tick(15000);
  CHECK_EQ((int)f.retries(), 2);
  f.tick(25000);
  CHECK_EQ((int)f.retries(), 3);
  CHECK_EQ((int)d.connects.size(), 3);  // three attempts of the same network
  f.tick(35000);
  CHECK(f.state() == NetState::Scanning);
}

TEST(wifi_fsm_loss_recovered_by_quick_retry) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10)};
  f.begin(s, 1, 0, 0);
  f.onConnected(1000);
  f.onLinkLost(5000);
  f.onConnected(7000);
  CHECK(f.state() == NetState::Connected);
  CHECK_EQ((int)f.retries(), 0);
}

TEST(wifi_fsm_added_network_tried_at_once) {
  FakeDriver d;
  WifiFsm f(d);
  f.begin(nullptr, 0, kNoSlot, 0);
  SavedNet s[] = {saved(0, "A", 10)};
  f.setSaved(s, 1, 5000);
  CHECK(f.state() == NetState::Scanning);
  CHECK(!f.needSetup());
}

TEST(wifi_fsm_deleting_connected_network_disconnects) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10), saved(1, "B", 10)};
  f.begin(s, 2, 0, 0);
  f.onConnected(1000);
  f.setSaved(&s[1], 1, 2000);
  CHECK(d.actions[d.actions.size() - 2] == std::string("disconnect"));
  CHECK(f.state() == NetState::Scanning);
  f.setSaved(nullptr, 0, 3000);
  CHECK(f.state() == NetState::Idle);
}

TEST(wifi_fsm_deleting_other_network_keeps_connection) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10), saved(1, "B", 10)};
  f.begin(s, 2, 0, 0);
  f.onConnected(1000);
  size_t before = d.actions.size();
  f.setSaved(&s[0], 1, 2000);
  CHECK(f.state() == NetState::Connected);
  CHECK_EQ(d.actions.size(), before);
}

TEST(wifi_fsm_connect_now_forced_slot_then_back_to_selection) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10), saved(4, "B", 10)};
  f.begin(s, 2, 0, 0);
  f.onConnected(1000);
  f.connectNow(4, 2000);
  CHECK(d.actions[d.actions.size() - 2] == std::string("disconnect"));
  CHECK(d.last() == std::string("connect 4"));
  f.tick(12000);  // B failed
  CHECK(f.state() == NetState::Scanning);
  f.connectNow(kNoSlot, 13000);
  CHECK(f.state() == NetState::Scanning);
}

TEST(wifi_fsm_pending_setup_page_connect) {
  FakeDriver d;
  WifiFsm f(d);
  f.begin(nullptr, 0, kNoSlot, 0);
  f.connectPending(1000);
  CHECK(d.last() == std::string("connect 254"));
  CHECK(!f.needSetup());
  f.onConnected(3000);
  CHECK(f.state() == NetState::Connected);
  f.adoptSlot(0);
  CHECK_EQ((int)f.current().slot, 0);
  SavedNet s[] = {saved(0, "New", 10)};
  f.setSaved(s, 1, 3500);
  CHECK(f.state() == NetState::Connected);  // its own slot: no disconnect
}

TEST(wifi_fsm_pending_failure_returns_to_saved_networks) {
  FakeDriver d;
  WifiFsm f(d);
  SavedNet s[] = {saved(0, "A", 10)};
  f.begin(s, 1, 0, 0);
  f.onConnected(1000);
  f.connectPending(2000);
  f.tick(12000);
  CHECK(f.state() == NetState::Scanning);
  // Without saved networks a failed setup attempt leaves the centre waiting for setup.
  FakeDriver d2;
  WifiFsm g(d2);
  g.begin(nullptr, 0, kNoSlot, 0);
  g.connectPending(1000);
  g.tick(11000);
  CHECK(g.state() == NetState::Idle);
  CHECK(g.needSetup());
}

TEST(wifi_store_reconnects_do_not_rewrite_flash) {
  StoreRig r;
  r.store.add("A", "12345678", 10, false);
  r.store.add("B", "12345678", 10, false);
  r.store.noteConnected(0, -60, 1800000000u);
  int slotWrites = r.mainKv.writes["ym-wifi/w00"];
  int lastWrites = r.mainKv.writes["ym-wifi/last"];
  for (int i = 1; i <= 50; ++i) r.store.noteConnected(0, (int8_t)(-60 - i % 7), 1800000000u + i * 60);  // flapping link
  CHECK_EQ(r.mainKv.writes["ym-wifi/w00"], slotWrites);
  CHECK_EQ(r.mainKv.writes["ym-wifi/last"], lastWrites);
  r.store.noteConnected(0, -70, 1800000000u + 86400);  // a day later: refreshed once
  CHECK_EQ(r.mainKv.writes["ym-wifi/w00"], slotWrites + 1);
  r.store.noteConnected(1, -50, 0);  // switch network, time unknown: slot and last written
  CHECK_EQ((int)r.store.last(), 1);
  CHECK_EQ(r.mainKv.writes["ym-wifi/last"], lastWrites + 1);
  int bWrites = r.mainKv.writes["ym-wifi/w01"];
  r.store.noteConnected(1, -40, 0);  // same network, time still unknown: nothing
  CHECK_EQ(r.mainKv.writes["ym-wifi/w01"], bWrites);
  r.store.noteConnected(1, -40, 1800000000u);  // time now known, never stored: once
  CHECK_EQ(r.mainKv.writes["ym-wifi/w01"], bWrites + 1);
}
