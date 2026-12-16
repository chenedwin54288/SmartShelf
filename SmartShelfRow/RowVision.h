#pragma once

#include "RowDetection.h"

bool startRowVision();
bool queueTestCapture(const DetectionRequest &request);
// Only after a deep sleep entered with verified sensor standby.
void resumeRowVisionStandby();
const char *rowVisionStatus();
bool rowVisionActive();
void pollRowVision(RowController &row, uint32_t now);

// Call from the same loop that polls vision. Standby can also be requested
// directly on boot for weight-only mode, without starting the inference task.
bool rowVisionBusy();
bool standbyRowVision();
