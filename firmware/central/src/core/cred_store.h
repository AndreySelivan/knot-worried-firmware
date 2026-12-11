#pragma once
// The ONLY access to secrets (FIRMWARE_ARCHITECTURE.md section 15): Wi-Fi passwords,
// AP password (set by the user; absent = open AP), server token. Lives in the nvs_sec partition.
// Portable: depends only on KvStore. Encryption later changes only this module.
#include <stddef.h>
#include <stdint.h>

#include "kv_store.h"

namespace ycred {

// Schema 2: the AP password is set by the user (absent = open access point).
constexpr uint16_t kCurrentSchema = 2;
constexpr uint8_t kWifiSlots = 20;

enum CredId : uint8_t {
  CRED_AP_PASS = 0,        // str; absent = open access point
  // 1: reserved (never reused)
  CRED_SERVER_TOKEN = 2,   // str: device key for the server, made once, never erased
  CRED_WIFI_PASS_0 = 3,    // str, slots 0..19
  CRED_COUNT = CRED_WIFI_PASS_0 + kWifiSlots,
};
inline CredId wifiPass(uint8_t slot) { return (CredId)(CRED_WIFI_PASS_0 + slot); }

enum class State : uint8_t { Fresh, Current, Newer };

class CredStore {
 public:
  explicit CredStore(ykv::KvStore& kv) : kv_(kv) {}

  State begin();
  bool writable() const { return state_ != State::Newer; }

  // get() copies into the caller's buffer (wipe it after use);
  // returns false if absent, wrong id or too small (out is then empty).
  bool get(CredId id, char* out, size_t cap);
  // Like get(), with the reason (D114): Ok; NotFound = no such secret; TooSmall; Error = the store cannot be read,
  // a wrong id, or secrets of a newer firmware (not read, so never taken for "absent").
  ykv::Result read(CredId id, char* out, size_t cap);
  bool set(CredId id, const char* value);
  bool isSet(CredId id);
  bool erase(CredId id);

  // AP password: 8..63 printable ASCII characters (WPA2 passphrase rules); "" = open network.
  static bool validApPassword(const char* p);
  bool setApPassword(const char* p);

  // Erases the AP password and all Wi-Fi passwords; the server key stays (FIRMWARE_ARCHITECTURE.md section 12, D72).
  bool factoryReset();

  static void wipe(void* p, size_t n);
  static const char* keyName(CredId id, char buf[8]);  // "ap_pass", "wp07", ...

 private:
  ykv::KvStore& kv_;
  State state_ = State::Fresh;
};

}  // namespace ycred
