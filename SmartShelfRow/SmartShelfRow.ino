#include "RowApp.h"
#include "RowMode.h"
#include "RowSleep.h"
#include "RowSync.h"
#include "RowVision.h"

namespace {
RowMode mode = RowMode::Running;
}

void setup() {
  Serial.begin(115200);
  const bool wake = isRowSleepWake();
  const uint32_t started = millis();
  mode = wake ? RowMode::Running : selectStartupMode();
  const uint32_t selected = millis();
  Serial.printf("TIMING t=%lu ms %s | startup_selection=%lu ms\n",
                (unsigned long)selected, wake ? "shelf wake" : "cold boot",
                (unsigned long)(selected - started));
  if (mode == RowMode::Running) {
    startRow("SmartShelf row starting", true);
    return;
  }
  Serial.println("SmartShelf row starting in test-mode");
  const bool cameraReady = startRowVision();
  if (!startRowSync(RowMode::Test, cameraReady)) Serial.println("AWS sync disabled or unavailable");
}

void loop() {
  if (mode == RowMode::Running) pollRow();
  else delay(25);
}
