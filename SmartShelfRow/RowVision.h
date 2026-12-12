#pragma once

#ifndef SMARTSHELF_BENCH
#define SMARTSHELF_BENCH 0
#endif

#if !SMARTSHELF_BENCH
#include "RowController.h"

void startRowVision();
// Only after a deep sleep entered with verified sensor standby.
void resumeRowVisionStandby();
const char *rowVisionStatus();
void pollRowVision(RowController &row, uint32_t now);

// Call from the same loop that polls vision. Standby can also be requested
// directly on boot for weight-only mode, without starting the inference task.
bool rowVisionBusy();
bool standbyRowVision();
#else
inline bool rowVisionBusy() { return false; }
inline bool standbyRowVision() { return true; }
#endif
