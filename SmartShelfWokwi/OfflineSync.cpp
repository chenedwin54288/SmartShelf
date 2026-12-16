#include "RowSleep.h"
#include "RowSync.h"

bool startRowSync(RowMode, bool) { return false; }
void offerSnapshot(const RowState &) {}
bool prepareRowSyncForSleep() { return true; }
void resumeRowSync() {}
RowWake takeRowWake(RowController &) { return RowWake::Cold; }
bool sleepUntilChange(const RowController &, int32_t, float) { return false; }
