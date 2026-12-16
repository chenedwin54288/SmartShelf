#pragma once

#include "RowDetection.h"

bool startRowVision();
void pollRowVision(RowController &row, uint32_t now);
bool queueTestCapture(const DetectionRequest &request);

bool rowVisionBusy();
bool rowVisionActive();
bool standbyRowVision();
// Resume after deep sleep entered with verified sensor standby.
void resumeRowVisionStandby();
