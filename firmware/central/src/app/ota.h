#pragma once
// Signed firmware update from the page and from the server (FIRMWARE_ARCHITECTURE.md section 13, D89-D94).
#include <Arduino.h>

#include <string>

class WebServer;

namespace ota {

void begin();                          // in setup(): rollback state, previous update result
void registerRoutes(WebServer& server);  // /api/ota (GET status, POST file), /api/ota/check (POST)
String statusJson();                   // running partition, version, last result, server offer and state
// Update from the server (t_sync): server base URL, each heartbeat answer, the heartbeat "ota" object, and
// one step (may download and install, then the supervisor restarts).
void attachServer(const char* baseUrl);
void onHeartbeat(const std::string& body);
std::string heartbeatOta();
void netTick();
bool pageUploadActive();  // a firmware file from the page is being written (the t_sync supervision waits, D114)
// Prototype serial: dltest <https-url> [delay_ms] (paced download measurement, nothing written).
bool handleCommand(const String& line, Print& out);
// Supervisor, every second after 10 s: self-test result (required checks and network) for a new image waiting
// for confirmation; images from the server also wait for the first heartbeat (D92).
// fail: failed required checks (self-test mask); network: station or AP up; optionalMissing: for the USB log.
// Until confirmed it keeps the missing conditions for the page and prints them every 30 s (D110).
void onSelfTest(uint32_t fail, bool network, uint32_t uptimeMs, const char* optionalMissing);
// Supervisor, just before a restart it was asked for: kept as the reason if the new firmware is not confirmed yet.
void noteRestart(const char* why);

}  // namespace ota
