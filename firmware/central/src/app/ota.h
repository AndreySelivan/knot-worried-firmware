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
// Prototype serial: dltest <https-url> [delay_ms] (paced download measurement, nothing written).
bool handleCommand(const String& line, Print& out);
// Supervisor, every second after 10 s: self-test result (required checks and network) for a new image waiting
// for confirmation; images from the server also wait for the first heartbeat (D92).
void onSelfTest(bool passed, uint32_t uptimeMs);

}  // namespace ota
