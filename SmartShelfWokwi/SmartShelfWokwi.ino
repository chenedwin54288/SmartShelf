#include "BenchVision.h"
#include "RowApp.h"

#include "RowSleep.h"

// The simulator doesn't emulate post-read DOUT or ULP sleep.
bool scaleDataReleased() { return true; }
RowWake takeRowWake(RowController &) { return RowWake::Cold; }
void sleepUntilChange(const RowController &, int32_t, float) {}
void printRowSleepStatus(RowWake, float, int32_t, float) {
  Serial.println("Wokwi runs C awake to simulate weight events. No ULP or power measurement.");
}

void setup() {
  Serial.begin(115200);
  startRow("SmartShelf row starting (Wokwi)");
  Serial.println("vision empty | vision unavailable | vision label|label");
}

void loop() {
  pollRow(handleBenchCommand);
}
