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
  assert(selector.select(CaptureOutcome::Verification, full, full, PhotoError::None, 200) == 0);
  assert(selector.select(CaptureOutcome::Verification, full, full, PhotoError::None, 29000) == 0);
  assert(selector.select(CaptureOutcome::Verification, low, full, PhotoError::None, 29500) == 0);
  assert(selector.select(CaptureOutcome::Discarded, full, misplaced, PhotoError::Capture, 30000) == 0);
  assert(selector.select(CaptureOutcome::RetryPending, full, review, PhotoError::Capture, 30100) == 0);
  assert(selector.select(CaptureOutcome::Verification, full, review, PhotoError::Capture, 30200) ==
         (PhotoReviewRequired | PhotoCameraError));
  assert(selector.select(CaptureOutcome::Verification, review, review, PhotoError::Capture, 30300) == 0);
  assert(selector.select(CaptureOutcome::Verification, full, full, PhotoError::Memory, 30350) == 0);
  assert(selector.select(CaptureOutcome::Verification, review, misplaced, PhotoError::None, 30400) == PhotoMisplaced);
  assert(selector.select(CaptureOutcome::Verification, misplaced, low, PhotoError::None, 30500) == PhotoLowStock);
  assert(selector.select(CaptureOutcome::Verification, low, assigned(0), PhotoError::None, 30600) == 0);
}

void retainsAlertsWhileAwaitingClockSync() {
  const uint32_t epoch = 1700000000;
  const uint32_t now = 10000;
  RowPhoto alert;
  alert.capturedAtMs = now - 2000;
  alert.reasons = PhotoReviewRequired;
  assert(alert.freshSinceCapture(now));
  assert(alert.supersedes({}, now));
  assert(!alert.stampForUpload(0, now));
  assert(alert.capturedAt == 0);
  assert(alert.stampForUpload(epoch, now));
  assert(alert.capturedAt == epoch - 2);
  assert(alert.stampForUpload(epoch + 1, now + 1000));
  assert(alert.capturedAt == epoch - 2);
  assert(!alert.freshSinceCapture(alert.capturedAtMs + PHOTO_PENDING_SECONDS * 1000));

  RowPhoto newerAlert = alert;
  newerAlert.capturedAtMs = now;
  assert(newerAlert.supersedes(alert, now));
  assert(!alert.supersedes(newerAlert, now));

  RowPhoto clockWrapped;
  clockWrapped.reasons = PhotoLowStock;
  clockWrapped.capturedAtMs = UINT32_MAX - 1499;
  assert(clockWrapped.stampForUpload(epoch, 500));
  assert(clockWrapped.capturedAt == epoch - 2);
}

void framesWireMetadata() {
  const char id[] = "0123456789abcdef0123456789abcdef";
  RowPhoto photo;
  photo.capturedAt = 1700000000;
  photo.revision = 42;
  photo.alert = Alert::Misplaced;
  photo.reasons = PhotoMisplaced | PhotoLowStock;
  photo.jpegSize = PHOTO_JPEG_LIMIT;
  char metadata[512];
  size_t length = formatPhotoMetadata(photo, id, metadata, sizeof(metadata));
  assert(length && metadata[length - 1] == '\n');
  assert(std::strstr(metadata, "\"reasons\":[\"misplaced\",\"low_stock\"]"));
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
  retainsAlertsWhileAwaitingClockSync();
  framesWireMetadata();
}
