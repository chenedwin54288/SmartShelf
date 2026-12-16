#include "RowSync.h"

bool startRowSync(StartupMode, bool) { return false; }
void offerSnapshot(const RowState &) {}
bool prepareRowSyncForSleep() { return false; }
void resumeRowSync() {}
