#include <cstring>

#include "core/cred_store.h"
#include "mem_kv_store.h"
#include "test.h"

using namespace ycred;

TEST(cred_older_schema_is_raised_and_keeps_secrets) {
  MemKvStore kv;
  kv.setU16("ym-cred", "schema", 1);
  kv.setStr("ym-cred", "wp00", "keepme123");
  CredStore c(kv);
  CHECK(c.begin() == State::Current);
  CHECK(c.isSet(wifiPass(0)));
  uint16_t v = 0;
  CHECK(kv.getU16("ym-cred", "schema", v) && v == kCurrentSchema);
}

TEST(cred_ap_password_validation) {
  CHECK(!CredStore::validApPassword("short7c"));
  CHECK(CredStore::validApPassword("eight888"));
  CHECK(CredStore::validApPassword(std::string(63, 'x').c_str()));
  CHECK(!CredStore::validApPassword(std::string(64, 'x').c_str()));
  CHECK(!CredStore::validApPassword("tab\there123"));
  CHECK(!CredStore::validApPassword("p\xC3\xA4ssword"));  // non-ASCII
  MemKvStore kv;
  CredStore c(kv);
  c.begin();
  CHECK(!c.setApPassword("short"));
  CHECK(c.setApPassword("Harbour-2026"));
  CHECK(c.isSet(CRED_AP_PASS));
  CHECK(c.setApPassword(""));  // back to an open network
  CHECK(!c.isSet(CRED_AP_PASS));
}

TEST(cred_wifi_passwords_and_buffers) {
  MemKvStore kv;
  CredStore c(kv);
  c.begin();
  CHECK(!c.isSet(wifiPass(7)));
  CHECK(c.set(wifiPass(7), "correct horse battery"));
  CHECK(c.isSet(wifiPass(7)));
  CHECK(kv.has("ym-cred", "wp07"));
  char buf[64];
  CHECK(c.get(wifiPass(7), buf, sizeof(buf)) && std::strcmp(buf, "correct horse battery") == 0);
  char small[8];
  std::memset(small, 'z', sizeof(small));
  CHECK(!c.get(wifiPass(7), small, sizeof(small)));
  for (char ch : small) CHECK(ch == 0);  // nothing partial left behind
  CHECK(!c.set(wifiPass(1), std::string(65, 'a').c_str()));  // longer than WPA2 allows
  CHECK(c.erase(wifiPass(7)));
  CHECK(!c.isSet(wifiPass(7)));
  CHECK(c.erase(wifiPass(7)));  // erasing an absent key is fine
  CHECK(!c.set((CredId)CRED_COUNT, "x"));
}

TEST(cred_factory_reset_erases_ap_password) {
  MemKvStore kv;
  CredStore c(kv);
  c.begin();
  CHECK(c.setApPassword("Harbour-2026"));
  c.set(CRED_SERVER_TOKEN, "tok");
  for (uint8_t i = 0; i < kWifiSlots; ++i) c.set(wifiPass(i), "pw");
  CHECK(c.factoryReset());
  CHECK(!c.isSet(CRED_AP_PASS));
  CHECK(c.isSet(CRED_SERVER_TOKEN));  // the server key survives a factory reset (D72)
  for (uint8_t i = 0; i < kWifiSlots; ++i) CHECK(!c.isSet(wifiPass(i)));
  CHECK(kv.has("ym-cred", "schema"));
}

TEST(cred_newer_schema_read_only) {
  MemKvStore kv;
  kv.setU16("ym-cred", "schema", 5);
  kv.setStr("ym-cred", "ap_pass", "fromFuture1");
  CredStore c(kv);
  CHECK(c.begin() == State::Newer);
  char b[16];
  CHECK(!c.get(CRED_AP_PASS, b, sizeof(b)));
  CHECK(!c.setApPassword("Harbour-2026"));
  CHECK(!c.factoryReset());
  CHECK(kv.has("ym-cred", "ap_pass"));
}

TEST(cred_key_names_fit_nvs) {
  char kb[8];
  for (int i = 0; i < CRED_COUNT; ++i) if (i != 1) CHECK(std::strlen(CredStore::keyName((CredId)i, kb)) <= ykv::kMaxNameLen);
  CHECK(std::strcmp(CredStore::keyName(wifiPass(19), kb), "wp19") == 0);
}

// read(): the reason, so that "absent" is never confused with "cannot be read" (D114).
TEST(cred_read_tells_absent_from_unreadable) {
  MemKvStore kv;
  CredStore c(kv);
  c.begin();
  char buf[80] = "x";
  CHECK(c.read(CRED_SERVER_TOKEN, buf, sizeof(buf)) == ykv::Result::NotFound);
  CHECK_EQ(buf[0], 0);
  CHECK(c.set(CRED_SERVER_TOKEN, "abc123"));
  CHECK(c.read(CRED_SERVER_TOKEN, buf, sizeof(buf)) == ykv::Result::Ok && !strcmp(buf, "abc123"));
  char small[3];
  CHECK(c.read(CRED_SERVER_TOKEN, small, sizeof(small)) == ykv::Result::TooSmall);
  CHECK(c.read((CredId)1, buf, sizeof(buf)) == ykv::Result::Error);  // reserved id
  kv.failGets = true;
  CHECK(c.read(CRED_SERVER_TOKEN, buf, sizeof(buf)) == ykv::Result::Error);
  CHECK(!c.get(CRED_SERVER_TOKEN, buf, sizeof(buf)));
  kv.failGets = false;
  kv.setU16("ym-cred", "schema", kCurrentSchema + 1);  // written by a newer firmware
  CredStore n(kv);
  CHECK(n.begin() == State::Newer);
  CHECK(n.read(CRED_SERVER_TOKEN, buf, sizeof(buf)) == ykv::Result::Error);
  CHECK(n.read(CRED_AP_PASS, buf, sizeof(buf)) == ykv::Result::Error);  // absent there too, but not readable
}
