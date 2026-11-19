#pragma once
// Items passed through the FreeRTOS queues (FIRMWARE_ARCHITECTURE.md section 4).
#include <stdint.h>
#include "../core/event_log.h"
#include "../core/log_types.h"

// q_net_cmd: t_web / t_io / supervisor -> t_net.
enum class NetCmdType : uint8_t {
  Connect,      // setup page: ssid + pass, saved only after it connects
  ApStart,
  ApStop,
  Add,          // ssid + pass + arg = priority
  Delete,       // arg = slot
  ConnectSlot,  // arg = slot, 255 = run the selection
  Scan,         // arg = 1: print the result to serial
  ApPassword,   // pass = new AP password, "" = open network
  Priority,     // arg = slot, arg2 = priority
};
struct NetCmd {
  NetCmdType type;
  uint8_t arg;
  uint8_t arg2;
  char ssid[33];
  char pass[65];  // wiped by t_net after use
};

// q_log: any task -> t_log. Time is taken when the event happens, not when it is written.
struct LogItem {
  ylog::LogEventInput ev;
  ylog::Stamp when;
};
