#pragma once

#include "RowController.h"

// XIAO ESP32-S3 Sense header pins, separate from the camera bus.
constexpr uint8_t HX711_DATA = 1;    // D0
constexpr uint8_t HX711_CLOCK = 2;   // D1
constexpr uint8_t REGISTER_PIN = 4;  // D3
constexpr uint8_t RESET_PIN = 5;     // D4

enum class RowWake { Cold, Weight, Register, Reset, SensorFault, Unknown };

bool isRowSleepWake();
// Restore the measured baseline and release the HX711 and button GPIOs.
// Call before initializing their digital drivers.
RowWake takeRowWake(RowController &row);

// A saved, stable row with Wi-Fi off can hand the pins to the ULP. Success
// enters deep sleep. A setup failure returns false with digital GPIO restored.
bool sleepUntilChange(const RowController &row, int32_t offset, float countsPerGram);
