#include "RowSync.h"

void setRowOffline(bool) {}
RowLink rowLink() { return {"unavailable", false, 0}; }

bool startRowSync(StartupMode, bool) { return false; }
void offerSnapshot(const RowState &) {}
bool prepareRowSyncForSleep() { return false; }
void resumeRowSync() {}
