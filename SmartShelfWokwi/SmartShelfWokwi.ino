#include "BenchVision.h"
#include "RowApp.h"

void setup() {
  Serial.begin(115200);
  startRow("SmartShelf row starting (Wokwi)");
}

void loop() {
  pollRow(handleBenchCommand);
}
