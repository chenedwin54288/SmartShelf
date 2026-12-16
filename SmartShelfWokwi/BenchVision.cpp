#include "BenchVision.h"
#include "RowVision.h"

#include <Arduino.h>
#include <cstring>

namespace {
Observation benchObservation;
bool active = false;
}

bool handleBenchCommand(const char *command) {
  if (strncmp(command, "vision ", 7) != 0) return false;

  Observation next;
  const char *input = command + 7;
  if (strcmp(input, "unavailable") != 0) {
    next.available = true;
    if (strcmp(input, "empty") == 0) input += strlen(input);
    // Pipe separators also allow product labels with spaces.
    while (*input) {
      const size_t length = strcspn(input, "|");
      if (next.count == OBSERVATION_LIMIT || !length || length >= PRODUCT_LABEL_SIZE) {
        Serial.println("Use vision empty, vision unavailable, or vision label|label");
        return true;
      }
      char *label = next.labels[next.count++];
      memcpy(label, input, length);
      if (!validProductLabel(label)) {
        Serial.println("Invalid product label");
        return true;
      }
      input += length;
      if (*input == '|') {
        ++input;
        if (*input == '\0') {
          Serial.println("Provide a label after each separator");
          return true;
        }
      }
    }
  }
  benchObservation = next;
  Serial.println("Bench observation updated");
  return true;
}

bool startRowVision() { active = true; return true; }
void resumeRowVisionStandby() { active = false; }
bool standbyRowVision() { active = false; return true; }
bool rowVisionBusy() { return false; }
bool rowVisionActive() { return active; }
const char *rowVisionStatus() { return active ? "simulated" : "standby"; }

void pollRowVision(RowController &row, uint32_t now) {
  if (const uint32_t token = row.requestCapture(now)) {
    active = true;
    row.finishCapture(token, benchObservation, now);
    if (row.strategy().sleeps) active = false;
  }
}
