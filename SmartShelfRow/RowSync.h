#pragma once

#include "RowController.h"

// Called from the sketch only. Offer the latest durable revision on every boot.
bool startRowSync();
void offerSnapshot(const RowState &state);

// Poll while the row is idle and saved. The worker drains the latest update
// and stops Wi-Fi. A newer snapshot cancels the request and resumes sync.
bool prepareRowSyncForSleep();
// Cancel a pending or completed stop even if the inventory did not change.
void resumeRowSync();
