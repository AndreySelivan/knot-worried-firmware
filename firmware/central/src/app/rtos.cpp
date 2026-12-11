#include "rtos.h"

#include <esp_attr.h>
#include <esp_task_wdt.h>
#include <string.h>

#include "../app_config.h"
#include "messages.h"

namespace rtos {

QueueHandle_t qLog = nullptr;
QueueHandle_t qNetCmd = nullptr;

namespace {

struct OwnTask {
  const char* name;
  TaskHandle_t handle;
  uint32_t stackBytes;  // 0 = not created by us (loopTask)
};

constexpr size_t kMaxOwn = 12;
OwnTask own[kMaxOwn];
size_t ownCount = 0;
// Last watchdog feed of each registered task (ticks) and whether it is subscribed: read by the watchdog ISR to
// name the task that stopped feeding (D97).
volatile TickType_t lastFeed[kMaxOwn];
volatile bool subscribed[kMaxOwn];

// Survives the software reset after the watchdog panic (not a power cycle).
constexpr uint32_t kNoteMagic = 0x57445431;  // "WDT1"
constexpr uint32_t kSoftMagic = 0x53574431;  // "SWD1": restart asked by the supervisor (D114)
struct WdtNote {
  uint32_t magic;
  uint32_t task;  // index + 1 in the registry, 0 = none of ours
};
RTC_NOINIT_ATTR WdtNote wdtNote;

int ownIndex(TaskHandle_t h) {
  for (size_t i = 0; i < ownCount; ++i)
    if (own[i].handle == h) return (int)i;
  return -1;
}

void remember(const char* name, TaskHandle_t h, uint32_t stack) {
  if (ownCount < kMaxOwn) own[ownCount++] = {name, h, stack};
}

const OwnTask* findOwn(TaskHandle_t h) {
  for (size_t i = 0; i < ownCount; ++i)
    if (own[i].handle == h) return &own[i];
  return nullptr;
}

char stateChar(eTaskState s) {
  switch (s) {
    case eRunning:   return 'X';
    case eReady:     return 'R';
    case eBlocked:   return 'B';
    case eSuspended: return 'S';
    case eDeleted:   return 'D';
    default:         return '?';
  }
}

}  // namespace

bool createQueues() {
  qLog = xQueueCreate(cfg::kQueueLog, sizeof(LogItem));
  qNetCmd = xQueueCreate(cfg::kQueueNetCmd, sizeof(NetCmd));
  return qLog && qNetCmd;
}

bool configureWatchdog() {
  esp_task_wdt_config_t c = {};
  c.timeout_ms = cfg::kWdtTimeoutMs;
  c.idle_core_mask = 1u << 0;  // keep the core default: idle task of core 0 only
  c.trigger_panic = true;
  return esp_task_wdt_reconfigure(&c) == ESP_OK;
}

bool startTask(TaskFunction_t fn, const char* name, uint32_t stackBytes, unsigned prio) {
  TaskHandle_t h = nullptr;
  BaseType_t ok = xTaskCreatePinnedToCore(fn, name, stackBytes, nullptr, prio, &h, cfg::kAppCore);
  if (ok != pdPASS) return false;
  remember(name, h, stackBytes);
  return true;
}

void registerCurrentTask(const char* name) { remember(name, xTaskGetCurrentTaskHandle(), 0); }

void watchdogSubscribe() {
  esp_task_wdt_add(nullptr);
  int i = ownIndex(xTaskGetCurrentTaskHandle());
  if (i >= 0) {
    lastFeed[i] = xTaskGetTickCount();
    subscribed[i] = true;
  }
}

void watchdogFeed() {
  esp_task_wdt_reset();
  int i = ownIndex(xTaskGetCurrentTaskHandle());
  if (i >= 0) lastFeed[i] = xTaskGetTickCount();
}

int takeWatchdogNote(bool* soft) {
  bool s = wdtNote.magic == kSoftMagic;
  int t = wdtNote.magic == kNoteMagic || s ? (int)wdtNote.task : 0;
  wdtNote.magic = 0;
  if (soft) *soft = s;
  return t;
}

void noteSoftWatchdog(int number) {
  wdtNote.task = (uint32_t)number;
  wdtNote.magic = kSoftMagic;
}

int taskNumber(const char* name) {
  for (size_t i = 0; i < ownCount; ++i)
    if (strcmp(own[i].name, name) == 0) return (int)i + 1;
  return 0;
}

const char* taskName(int number) {
  return number >= 1 && (size_t)number <= ownCount ? own[number - 1].name : "unknown";
}

size_t missingTasks() {
  UBaseType_t n = uxTaskGetNumberOfTasks();
  TaskStatus_t* st = (TaskStatus_t*)malloc(sizeof(TaskStatus_t) * (n + 4));
  if (!st) return 0;
  n = uxTaskGetSystemState(st, n + 4, nullptr);
  size_t missing = 0;
  for (size_t k = 0; k < ownCount; ++k) {
    bool found = false;
    for (UBaseType_t i = 0; i < n; ++i) found |= st[i].xHandle == own[k].handle;
    missing += found ? 0 : 1;
  }
  free(st);
  return missing;
}

void printTaskReport(Print& out) {
  UBaseType_t n = uxTaskGetNumberOfTasks();
  TaskStatus_t* st = (TaskStatus_t*)malloc(sizeof(TaskStatus_t) * (n + 4));
  if (!st) {
    out.println("[tasks] out of memory");
    return;
  }
  uint32_t total = 0;
  n = uxTaskGetSystemState(st, n + 4, &total);

  out.printf("[tasks] %u tasks, heap free %lu B (min %lu B), PSRAM free %lu B\n", (unsigned)n,
             (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap(),
             (unsigned long)ESP.getFreePsram());
  out.println("[tasks]   name             st prio core  stack-free  wdt");
  // Our tasks first, in registration order, then everything else.
  for (int pass = 0; pass < 2; ++pass) {
    for (UBaseType_t i = 0; i < n; ++i) {
      const OwnTask* o = findOwn(st[i].xHandle);
      if ((pass == 0) != (o != nullptr)) continue;
      int core = (st[i].xCoreID == tskNO_AFFINITY) ? -1 : (int)st[i].xCoreID;
      bool wdt = esp_task_wdt_status(st[i].xHandle) == ESP_OK;
      out.printf("[tasks] %c %-16s %c  %4u  %4s  %7lu B  %s\n", o ? '*' : ' ', st[i].pcTaskName,
                 stateChar(st[i].eCurrentState), (unsigned)st[i].uxCurrentPriority,
                 core < 0 ? "any" : (core == 0 ? "0" : "1"),
                 (unsigned long)st[i].usStackHighWaterMark, wdt ? "yes" : "-");
    }
  }
  // Registered tasks that no longer exist.
  for (size_t k = 0; k < ownCount; ++k) {
    bool found = false;
    for (UBaseType_t i = 0; i < n; ++i) found |= (st[i].xHandle == own[k].handle);
    if (!found) out.printf("[tasks] * %-16s MISSING\n", own[k].name);
  }
  out.println("[tasks] * = Yacht Monitor task; st: X running, R ready, B blocked, S suspended");
  free(st);
}

}  // namespace rtos

// Task watchdog ISR, just before the panic: remember which of our subscribed tasks has not fed it the longest
// (at least the timeout). No flash access here: plain RAM only.
extern "C" void IRAM_ATTR esp_task_wdt_isr_user_handler(void) {
  using namespace rtos;
  TickType_t now = xTaskGetTickCountFromISR();
  TickType_t oldest = pdMS_TO_TICKS(cfg::kWdtTimeoutMs) - 1;
  uint32_t task = 0;
  for (size_t i = 0; i < ownCount; ++i) {
    if (!subscribed[i]) continue;
    TickType_t age = now - lastFeed[i];
    if (age > oldest) {
      oldest = age;
      task = (uint32_t)i + 1;
    }
  }
  wdtNote.task = task;
  wdtNote.magic = kNoteMagic;
}
