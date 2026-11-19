#pragma once
// t_net: Wi-Fi station with up to 20 saved networks, the centre's access point and its policy,
// captive DNS. Decisions come from core/wifi_logic; this module talks to the radio.
// Other tasks send commands with post() and read snapshots with state() / scan().
#include <Arduino.h>

#include "../core/wifi_logic.h"
#include "messages.h"

namespace wifi_mgr {

struct State {
  bool staConnected;
  uint8_t slot;            // connected slot, ywifi::kNoSlot if none
  uint8_t netState;        // ywifi::NetState
  bool connectPending;     // setup page attempt running
  bool apActive;
  bool apSecured;          // WPA2 password set
  uint8_t apSubnet;        // index into ywifi::kApSubnets
  uint8_t apClients;
  int32_t apSecondsToOff;  // -1 = will not turn itself off
  uint32_t apIp;           // host byte order, 0 if off
  uint8_t channel;
  char apSsid[24];
};

void beginEarly(const char* deviceId);  // in setup(): Wi-Fi mode and options
void taskFn(void*);
bool post(const NetCmd& cmd);
State state();
// Runs a scan through t_net (it owns the radio) and copies the result. Blocks up to timeoutMs.
size_t scan(ywifi::ScanNet* out, size_t cap, uint32_t timeoutMs);
String ipString(uint32_t hostOrderIp);

// Saved networks without passwords (read-only from any task).
struct SavedView {
  uint8_t slot, priority;
  int8_t lastRssi;
  uint32_t lastOkUtc;
  bool hasPassword, hidden, lastGood;
  char ssid[33];
};
size_t savedList(SavedView* out, size_t cap);
int8_t rssi();         // 0 if not connected
uint32_t stationUpMs();  // since the station connected without a break; 0 if not connected
String stationIp();    // "" if not connected
String stationSsid();
// Prototype serial commands: wifiadd, wifidel, wifilist, wifiscan, wificonnect, apon, apoff, appass.
bool handleCommand(const String& line, Print& out);

}  // namespace wifi_mgr
