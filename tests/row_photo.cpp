#include "../SmartShelfRow/RowPhoto.h"

#include <cassert>
#include <cstring>

namespace {
RowState assigned(uint8_t count, Alert alert = Alert::None) {
  RowState row;
  std::strcpy(row.product, "cake");
  row.count = count;
  row.alert = alert;
  return row;
}

void selectsOnlyFinalChecks() {
  RowPhotoSelector selector;
  const auto full = assigned(2);
  const auto low = assigned(1);
  const auto misplaced = assigned(2, Alert::Misplaced);
  const auto review = assigned(2, Alert::ReviewRequired);

  assert(selector.select(CaptureOutcome::Registration, {}, low, PhotoError::None, 100) == PhotoLowStock);
  assert(selector.select(CaptureOutcome::Verification, full, full, PhotoError::None, 200) == PhotoPeriodic);
  assert(selector.select(CaptureOutcome::Verification, full, full, PhotoError::None, 29000) == 0);
  assert(selector.select(CaptureOutcome::Discarded, full, misplaced, PhotoError::Capture, 30000) == 0);
  assert(selector.select(CaptureOutcome::RetryPending, full, review, PhotoError::Capture, 30100) == 0);
  assert(selector.select(CaptureOutcome::Verification, full, review, PhotoError::Capture, 30200) ==
         (PhotoPeriodic | PhotoReviewRequired | PhotoCameraError));
  assert(selector.select(CaptureOutcome::Verification, review, review, PhotoError::Capture, 30300) == 0);
  assert(selector.select(CaptureOutcome::Verification, review, misplaced, PhotoError::None, 30400) == PhotoMisplaced);
  assert(selector.select(CaptureOutcome::Verification, misplaced, low, PhotoError::None, 30500) == PhotoLowStock);
}

void prioritizesFreshAlerts() {
  const uint32_t epoch = 1700000000;
  RowPhoto alert;
  alert.capturedAt = epoch - 10;
  alert.reasons = PhotoReviewRequired;
  RowPhoto periodic;
  periodic.capturedAt = epoch;
  periodic.reasons = PhotoPeriodic;
  assert(alert.fresh(epoch));
  assert(alert.supersedes(periodic, epoch));
  assert(!periodic.supersedes(alert, epoch));
  assert(!alert.fresh(alert.capturedAt + PHOTO_PENDING_SECONDS));
  assert(periodic.supersedes(alert, alert.capturedAt + PHOTO_PENDING_SECONDS));
  assert(!periodic.supersedes(alert, periodic.capturedAt + PHOTO_PENDING_SECONDS));

  RowPhoto newerAlert = alert;
  newerAlert.capturedAt = epoch;
  assert(newerAlert.supersedes(alert, epoch));
  assert(!alert.supersedes(newerAlert, epoch));
}

void framesWireMetadata() {
  const char id[] = "0123456789abcdef0123456789abcdef";
  RowPhoto photo;
  photo.capturedAt = 1700000000;
  photo.revision = 42;
  photo.alert = Alert::Misplaced;
  photo.reasons = PhotoPeriodic | PhotoMisplaced;
  photo.jpegSize = PHOTO_JPEG_LIMIT;
  char metadata[512];
  size_t length = formatPhotoMetadata(photo, id, metadata, sizeof(metadata));
  assert(length && metadata[length - 1] == '\n');
  assert(std::strstr(metadata, "\"reasons\":[\"periodic\",\"misplaced\"]"));
  assert(std::strstr(metadata, "\"jpeg_bytes\":57344"));

  photo.reasons = PhotoCameraError;
  photo.error = PhotoError::Capture;
  photo.jpegSize = 0;
  length = formatPhotoMetadata(photo, id, metadata, sizeof(metadata));
  assert(length && metadata[length - 1] == '\n');
  assert(std::strstr(metadata, "\"jpeg_bytes\":0,\"error\":\"camera_capture\""));
  assert(!formatPhotoMetadata(photo, id, metadata, 8));
}
}

int main() {
  selectsOnlyFinalChecks();
  prioritizesFreshAlerts();
  framesWireMetadata();
}
