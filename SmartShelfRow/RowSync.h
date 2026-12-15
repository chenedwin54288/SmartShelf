#pragma once

#include "RowDetection.h"
#include "RowMode.h"

void startRowNetwork();
bool rowWifiConnected();
bool startRowSync(RowMode mode, bool cameraReady);
void offerSnapshot(const RowState &state);
uint32_t rowPhotoTime();
// Takes ownership of the JPEG, including when the event is dropped.
void offerRowPhoto(const RowPhoto &photo);
void offerDetectionResult(const DetectionResult &result);
