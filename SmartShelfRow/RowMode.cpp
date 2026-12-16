#include "RowMode.h"
#include "RowSync.h"

#include <Arduino.h>
#include <cstring>

RowMode selectStartupMode() {
  constexpr uint32_t WIFI_WAIT_MS = 10000;
  constexpr uint32_t MODE_WAIT_MS = 30000;
  startRowNetwork();
  const uint32_t startedAt = millis();
  while (!pollStartupWiFi() && millis() - startedAt < WIFI_WAIT_MS) delay(25);

  Serial.println("Enter test-mode or run-mode within 30 seconds. Default: run-mode.");
  const uint32_t promptedAt = millis();
  char command[16] = {};
  size_t length = 0;
  bool overflow = false;
  while (millis() - promptedAt < MODE_WAIT_MS) {
    pollStartupWiFi();
    if (!Serial.available()) {
      delay(10);
      continue;
    }
    const char ch = Serial.read();
    if (ch == '\r' || ch == '\n') {
      if (!length && !overflow) continue;
      command[length] = '\0';
      if (!overflow && strcmp(command, "test-mode") == 0) return RowMode::Test;
      if (!overflow && strcmp(command, "run-mode") == 0) return RowMode::Running;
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
  return RowMode::Running;
}
