#include "BenchVision.h"
#include "RowApp.h"

void setup() {
  startRow("SmartShelf row starting (Wokwi)");
}

void loop() {
  pollRow(handleBenchCommand);
}
