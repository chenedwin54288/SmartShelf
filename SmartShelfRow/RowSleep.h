#pragma once

#include "RowController.h"

// XIAO ESP32-S3 Sense header pins, separate from the camera bus.
constexpr uint8_t HX711_DATA = 1;    // D0
constexpr uint8_t HX711_CLOCK = 2;   // D1
constexpr uint8_t REGISTER_PIN = 4;  // D3
constexpr uint8_t RESET_PIN = 5;     // D4

// Called before configuring the normal GPIO drivers.
enum class RowWake { Cold, Weight, Register, Reset, SensorFault };
RowWake takeRowWake(RowController &row);

// Called only with a saved, stable row, no capture in flight and Wi-Fi off.
// Success enters deep sleep. A failure returns with the digital GPIO restored.
void sleepUntilChange(const RowController &row, int32_t offset, float countsPerGram);

void printRowSleepStatus(RowWake wake, float baselineGrams, int32_t offset, float countsPerGram);
