#pragma once

#include "RowController.h"
#include <stddef.h>

constexpr size_t PHOTO_JPEG_LIMIT = 56 * 1024;
constexpr size_t PHOTO_METADATA_LIMIT = 4 * 1024;
constexpr uint32_t PHOTO_PENDING_SECONDS = 120;

enum PhotoReason : uint8_t {
  PhotoMisplaced = 1 << 0, PhotoReviewRequired = 1 << 1,
  PhotoLowStock = 1 << 2, PhotoCameraError = 1 << 3,
};

enum class PhotoError : uint8_t { None, Capture, Decode, Inference, TooLarge, Memory };

struct RowPhoto {
  uint32_t capturedAt = 0;
  uint32_t capturedAtMs = 0;
  uint32_t revision = 0;
  Alert alert = Alert::None;
  uint8_t reasons = 0;
  PhotoError error = PhotoError::None;
  uint8_t *jpeg = nullptr;
  size_t jpegSize = 0;

  bool fresh(uint32_t epoch) const;
  bool freshSinceCapture(uint32_t now) const;
  bool supersedes(const RowPhoto &pending, uint32_t now) const;
  bool stampForUpload(uint32_t epoch, uint32_t now);
};

class RowPhotoSelector {
 public:
  uint8_t select(CaptureOutcome outcome, const RowState &before, const RowState &after,
                 PhotoError error, uint32_t now);
};

size_t formatPhotoMetadata(const RowPhoto &photo, const char *id, char *output, size_t size,
                           bool sharedAck = false);
const char *photoErrorName(PhotoError error);
