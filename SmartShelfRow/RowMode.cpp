#include "RowMode.h"
#include "RowSync.h"

#include <Arduino.h>
#include <esp_sleep.h>
#include <cstring>

StartupMode selectStartupMode(bool allowNetwork) {
  // Wake handling must restore RTC state immediately, before starting Wi-Fi.
  const auto wake = esp_sleep_get_wakeup_cause();
  if (wake == ESP_SLEEP_WAKEUP_ULP || wake == ESP_SLEEP_WAKEUP_EXT1) return StartupMode::Running;

  constexpr uint32_t WIFI_WAIT_MS = 10000;
  constexpr uint32_t MODE_WAIT_MS = 30000;
  if (allowNetwork) {
    startRowNetwork();
    const uint32_t startedAt = millis();
    while (!rowWifiConnected() && millis() - startedAt < WIFI_WAIT_MS) delay(25);
  }

  Serial.println("Enter test-mode or run-mode within 30 seconds. Default: run-mode.");
  const uint32_t promptedAt = millis();
  char command[16] = {};
  size_t length = 0;
  bool overflow = false;
  while (millis() - promptedAt < MODE_WAIT_MS) {
    if (!Serial.available()) {
      delay(10);
      continue;
    }
    const char ch = Serial.read();
    if (ch == '\r' || ch == '\n') {
      if (!length && !overflow) continue;
      command[length] = '\0';
      // SmartShelf Lab polls status during startup. Never let a poll choose a boot mode.
      if (!overflow && strcmp(command, "status") == 0) {
        length = 0;
        continue;
      }
      if (!overflow && strcmp(command, "test-mode") == 0) return StartupMode::Test;
      if (!overflow && strcmp(command, "run-mode") == 0) return StartupMode::Running;
      Serial.println("Enter test-mode or run-mode.");
      length = 0;
      overflow = false;
    } else if (length < sizeof(command) - 1) {
      command[length++] = ch;
    } else {
      overflow = true;
    }
  }
  Serial.println("Starting run-mode.");
  return StartupMode::Running;
}
