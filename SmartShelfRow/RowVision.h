#pragma once

#include "RowDetection.h"

bool startRowVision();
void pollRowVision(RowController &row, uint32_t now);
bool queueTestCapture(const DetectionRequest &request);
