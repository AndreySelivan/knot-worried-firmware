#pragma once
// t_sync: server binding and log upload (core/sync_client over HTTPS). Protocol: docs/SERVER_API.md.
// The page and serial talk to it through requests; it never blocks them on the network.
#include <Arduino.h>

#include "../core/sync_client.h"

namespace cloud {

// t_sync life mark (D114): esp_timer ms of its last loop pass or received download block, 0 = not started.
uint64_t lastAliveMs();
void markAlive();  // t_sync only

bool begin(const char* deviceId);  // "YM-<MAC>"; after storage and the log, before the task starts
void taskFn(void*);
ysync::Status status();         // snapshot, any task
String serverUrl();
// From the page: queue a claim (validated here) / forget the binding locally.
ysync::ClaimResult requestClaim(const char* email);
void requestUnlink();
// Update screen "Check now": a heartbeat on the next t_sync step (any task).
void requestHeartbeat();
// Sensors page saved: thresholds or names may have changed; heartbeat "limits" (D105) or "chd" (D108) at once if
// they did.
void limitsChanged();
uint32_t heartbeatsOk();  // accepted heartbeats since start (any task)
// Firmware download with the device headers. t_sync only (ota::netTick runs there).
ysync::FetchResult fetchFirmware(const char* path, uint32_t from, ysync::ChunkSink sink, void* ctx);
// ym-net/sync_on: requests to the server only while on.
bool syncEnabled();
bool setSync(bool on);
// Factory reset: binding keys (the key itself is erased by CredStore::factoryReset).
bool eraseBinding();
// Serial: `cloud` prints the state (never the key), `cloud on|off`.
bool handleCommand(const String& line, Print& out);

}  // namespace cloud
