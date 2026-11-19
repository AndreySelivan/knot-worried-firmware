#include "core/button.h"
#include "core/cred_store.h"
#include "core/settings.h"
#include "mem_kv_store.h"
#include "test.h"

using namespace yio;

static ButtonEvent run(Button& b, bool pressed, uint64_t from, uint64_t to, ButtonEvent* seen = nullptr) {
  ButtonEvent last = ButtonEvent::None;
  for (uint64_t t = from; t < to; t += 10) {
    ButtonEvent e = b.update(pressed, t);
    if (e != ButtonEvent::None) {
      last = e;
      if (seen) *seen = e;
    }
  }
  return last;
}

TEST(button_short_press) {
  Button b;
  CHECK(run(b, false, 0, 100) == ButtonEvent::None);
  CHECK(run(b, true, 100, 400) == ButtonEvent::None);  // nothing while held
  CHECK(run(b, false, 400, 600) == ButtonEvent::ShortPress);
}

TEST(button_bounce_and_glitch_ignored) {
  Button b;
  uint64_t t = 0;
  for (int i = 0; i < 5; ++i) {  // 20 ms glitches: shorter than the debounce
    b.update(true, t);
    b.update(true, t + 10);
    b.update(false, t + 20);
    t += 100;
  }
  CHECK(run(b, false, t, t + 200) == ButtonEvent::None);
}

TEST(button_medium_press_does_nothing) {
  Button b;
  run(b, true, 0, 2000);  // 2 s: too long for short, too short for the warning
  CHECK(run(b, false, 2000, 2200) == ButtonEvent::None);
}

TEST(button_hold_warns_then_resets_once) {
  Button b;
  ButtonEvent e = ButtonEvent::None;
  run(b, true, 0, 3100, &e);
  CHECK(e == ButtonEvent::HoldWarning);
  e = ButtonEvent::None;
  run(b, true, 3100, 9900, &e);
  CHECK(e == ButtonEvent::None);
  run(b, true, 9900, 12000, &e);
  CHECK(e == ButtonEvent::FactoryReset);
  e = ButtonEvent::None;
  run(b, true, 12000, 20000, &e);  // still held: no second reset
  CHECK(e == ButtonEvent::None);
  CHECK(run(b, false, 20000, 20200) == ButtonEvent::None);  // release after reset is not a short press
}

TEST(button_released_after_warning_no_short_press) {
  Button b;
  run(b, true, 0, 5000);
  CHECK(run(b, false, 5000, 5200) == ButtonEvent::None);
}

// Factory reset as health::factoryReset() does it: settings + secrets (D59: sensors, time, log settings stay).
TEST(factory_reset_keeps_installation_settings) {
  MemKvStore kv, sec;
  ysettings::Settings s(kv);
  s.begin();
  ycred::CredStore c(sec);
  c.begin();
  uint8_t cfg[3] = {1, 2, 3};
  s.setBlob(ysettings::Key::SensorCfg, cfg, 3);
  s.setNum(ysettings::Key::LogProfile, 0);
  s.setNum(ysettings::Key::NtpOn, 0);
  s.setStr(ysettings::Key::NtpServer, "time.example");
  s.setNum(ysettings::Key::TimeSource, 2);
  s.setNum(ysettings::Key::ApIdleMin, 30);
  s.setStr(ysettings::Key::ServerUrl, "https://srv");
  ysettings::WifiSlot w;
  strcpy(w.ssid, "Marina");
  s.setWifiSlot(3, w);
  c.set(ycred::wifiPass(3), "secret123");
  c.setApPassword("Harbour-2026");
  CHECK(s.factoryReset() && c.factoryReset());
  size_t n = sizeof(cfg);
  CHECK(s.getBlob(ysettings::Key::SensorCfg, cfg, n) && n == 3);
  CHECK_EQ(s.getNum(ysettings::Key::LogProfile), 0);
  CHECK_EQ(s.getNum(ysettings::Key::NtpOn), 0);
  CHECK_EQ(s.getNum(ysettings::Key::TimeSource), 2);
  char buf[32];
  CHECK(s.getStr(ysettings::Key::NtpServer, buf, sizeof(buf)) && std::string(buf) == "time.example");
  CHECK_EQ(s.getNum(ysettings::Key::ApIdleMin), 15);  // back to default
  CHECK(s.getStr(ysettings::Key::ServerUrl, buf, sizeof(buf)) && buf[0] == 0);
  CHECK(!s.getWifiSlot(3, w));
  CHECK(!c.isSet(ycred::wifiPass(3)));
  CHECK(!c.isSet(ycred::CRED_AP_PASS));
}
