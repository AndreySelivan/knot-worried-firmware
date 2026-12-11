#pragma once
// Queues, task registry, task watchdog and the task report.
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

namespace rtos {

extern QueueHandle_t qLog;
extern QueueHandle_t qNetCmd;

bool createQueues();

// Reconfigure the task watchdog to cfg::kWdtTimeoutMs (core default is 5 s).
bool configureWatchdog();

// Create a task pinned to cfg::kAppCore and remember it for the report.
bool startTask(TaskFunction_t fn, const char* name, uint32_t stackBytes, unsigned prio);

// Register the calling task (used for Arduino's loopTask).
void registerCurrentTask(const char* name);

// Called by each of our tasks at its start / in its loop.
void watchdogSubscribe();
void watchdogFeed();
// After a task watchdog reset: number of the task that stopped feeding (registration order: 1 t_log, 2 t_net,
// 3 t_web, 4 t_io, 5 t_sens, 6 t_sync, 7 loopTask), 0 unknown. Read once at start; clears the note.
int takeWatchdogNote(bool* soft = nullptr);
const char* taskName(int number);
int taskNumber(const char* name);  // registration number of one of our tasks by name, 0 = none
// Supervisor, just before a restart it asks for because a task made no progress (t_sync, D114): read by
// takeWatchdogNote() at the next start with soft = true.
void noteSoftWatchdog(int number);

// How many of our registered tasks no longer exist (self-test).
size_t missingTasks();

// Print every FreeRTOS task (ours marked) with state, priority, core and free stack.
void printTaskReport(Print& out);

}  // namespace rtos
