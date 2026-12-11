#pragma once
// Human-readable English text for events (serial, page, CSV).
#include <Arduino.h>
#include "../core/log_types.h"

String eventText(uint8_t type, uint8_t severity, uint32_t source, const uint8_t data[6], uint8_t flags = 0);
String sourceName(uint32_t source);            // "V1", "pump 1", "T1", "humidity", ...
String measurementText(const uint8_t data[6]); // "12.65 V" from the value/metric/unit layout
