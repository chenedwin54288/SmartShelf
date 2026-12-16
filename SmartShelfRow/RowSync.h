#pragma once

#include "RowDetection.h"
#include "RowMode.h"

void startRowNetwork();
bool rowWifiConnected();
struct RowLink {
  const char *radio;
  bool mqtt;
  uint32_t ack;
};
void setRowOffline(bool offline);
RowLink rowLink();
bool startRowSync(StartupMode mode, bool cameraReady);
void offerSnapshot(const RowState &state);

// Poll while the row is idle and saved. The worker drains the latest update
// and stops Wi-Fi. A newer snapshot cancels the request and resumes sync.
bool prepareRowSyncForSleep();
// Cancel a pending or completed stop even if the inventory did not change.
void resumeRowSync();

uint32_t rowPhotoTime();
// Takes ownership of the JPEG, including when the event is dropped.
void offerRowPhoto(const RowPhoto &photo);
// Takes ownership of the JPEG, including when the result is dropped.
void offerDetectionResult(const DetectionResult &result);
