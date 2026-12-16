#include "RowApp.h"
#include "RowMode.h"
#include "RowSync.h"
#include "RowSleep.h"
#include "RowVision.h"

namespace {
StartupMode mode = StartupMode::Running;
}

bool scaleDataReleased() {
  // Pulse 25 must return DOUT high. A short to ground is a sensor fault.
  return digitalRead(HX711_DATA) == HIGH;
}

void setup() {
  Serial.begin(115200);
  mode = selectStartupMode(!savedRowOffline());
  if (mode == StartupMode::Running) {
    startRow("SmartShelf row starting in run-mode");
    return;
  }
  Serial.println("SmartShelf row starting in test-mode");
  const bool cameraReady = startRowVision();
  if (!startRowSync(StartupMode::Test, cameraReady)) Serial.println("AWS sync disabled or unavailable");
}

void loop() {
  if (mode == StartupMode::Running) pollRow();
  else delay(25);
}
