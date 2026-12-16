#include "RowPhoto.h"

#include <cstdio>
#include <cstring>

const char *photoErrorName(PhotoError error) {
  switch (error) {
    case PhotoError::None: return "";
    case PhotoError::Capture: return "camera_capture";
    case PhotoError::Decode: return "image_decode";
    case PhotoError::Inference: return "inference";
    case PhotoError::TooLarge: return "frame_too_large";
    case PhotoError::Memory: return "image_memory";
  }
  return "camera_error";
}

namespace {
constexpr uint32_t PHOTO_CLOCK_MARGIN_SECONDS = 60;

bool enteredLowStock(const RowState &before, const RowState &after) {
  return after.product[0] && after.count <= 1 &&
         (before.count > 1 || strcmp(before.product, after.product) != 0);
}
}

bool RowPhoto::fresh(uint32_t epoch) const {
  if (!epoch || !capturedAt) return false;
  if (epoch < capturedAt) return capturedAt - epoch <= PHOTO_CLOCK_MARGIN_SECONDS;
  return epoch - capturedAt < PHOTO_PENDING_SECONDS;
}

bool RowPhoto::freshSinceCapture(uint32_t now) const {
  return reasons && now - capturedAtMs < PHOTO_PENDING_SECONDS * 1000;
}

bool RowPhoto::supersedes(const RowPhoto &pending, uint32_t now) const {
  if (!freshSinceCapture(now)) return false;
  return !pending.freshSinceCapture(now) || now - capturedAtMs <= now - pending.capturedAtMs;
}

bool RowPhoto::stampForUpload(uint32_t epoch, uint32_t now) {
  if (!freshSinceCapture(now)) return false;
  if (!capturedAt) {
    const uint32_t age = (now - capturedAtMs) / 1000;
    if (epoch <= age) return false;
    capturedAt = epoch - age;
  }
  return fresh(epoch);
}

uint8_t RowPhotoSelector::select(CaptureOutcome outcome, const RowState &before, const RowState &after,
                                PhotoError error, uint32_t) {
  if (outcome == CaptureOutcome::Discarded || outcome == CaptureOutcome::RetryPending) return 0;

  uint8_t reasons = 0;
  if (before.alert != after.alert) {
    if (after.alert == Alert::Misplaced) reasons |= PhotoMisplaced;
    if (after.alert == Alert::ReviewRequired) reasons |= PhotoReviewRequired;
  }
  if (enteredLowStock(before, after)) reasons |= PhotoLowStock;
  if (reasons && error != PhotoError::None) reasons |= PhotoCameraError;
  return reasons;
}

size_t formatPhotoMetadata(const RowPhoto &photo, const char *id, char *output, size_t size,
                           bool sharedAck) {
  constexpr struct { PhotoReason reason; const char *name; } reasonNames[] = {
      {PhotoMisplaced, "misplaced"}, {PhotoReviewRequired, "review_required"},
      {PhotoLowStock, "low_stock"}, {PhotoCameraError, "camera_error"},
  };
  char reasons[96] = {};
  size_t used = 0;
  for (const auto &reason : reasonNames) {
    if (!(photo.reasons & reason.reason)) continue;
    const int written = snprintf(reasons + used, sizeof(reasons) - used,
                                 "%s\"%s\"", used ? "," : "", reason.name);
    if (written < 0 || static_cast<size_t>(written) >= sizeof(reasons) - used) return 0;
    used += written;
  }
  if (!used) return 0;

  char error[48] = {};
  if (photo.error != PhotoError::None) {
    snprintf(error, sizeof(error), ",\"error\":\"%s\"", photoErrorName(photo.error));
  }
  const int length = snprintf(output, size,
      "{\"schema_version\":1,\"capture_id\":\"%s\",\"captured_at\":%lu,\"revision\":%lu,"
      "\"reasons\":[%s],\"alert\":\"%s\",\"jpeg_bytes\":%zu%s%s}\n",
      id, static_cast<unsigned long>(photo.capturedAt), static_cast<unsigned long>(photo.revision),
      reasons, alertName(photo.alert), photo.jpegSize, error,
      sharedAck ? ",\"ack_channel\":\"shared\"" : "");
  if (length < 0 || static_cast<size_t>(length) >= size ||
      static_cast<size_t>(length) > PHOTO_METADATA_LIMIT + 1) return 0;
  return static_cast<size_t>(length);
}
