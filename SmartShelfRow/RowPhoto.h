#pragma once

#include "RowController.h"
#include <stddef.h>

constexpr size_t PHOTO_JPEG_LIMIT = 56 * 1024;
constexpr size_t PHOTO_METADATA_LIMIT = 4 * 1024;
constexpr uint32_t PHOTO_PENDING_SECONDS = 120;

enum PhotoReason : uint8_t {
  PhotoPeriodic = 1 << 0, PhotoMisplaced = 1 << 1, PhotoReviewRequired = 1 << 2,
  PhotoLowStock = 1 << 3, PhotoCameraError = 1 << 4,
};

enum class PhotoError : uint8_t { None, Capture, Decode, Inference, TooLarge, Memory };

struct RowPhoto {
  uint32_t capturedAt = 0;
  uint32_t revision = 0;
  Alert alert = Alert::None;
  uint8_t reasons = 0;
  PhotoError error = PhotoError::None;
  uint8_t *jpeg = nullptr;
  size_t jpegSize = 0;

  bool fresh(uint32_t epoch) const;
  bool urgent() const { return (reasons & ~PhotoPeriodic) != 0; }
  bool supersedes(const RowPhoto &pending, uint32_t epoch) const;
};

class RowPhotoSelector {
 public:
  uint8_t select(CaptureOutcome outcome, const RowState &before, const RowState &after,
                 PhotoError error, uint32_t now);

 private:
  uint32_t lastPeriodic_ = 0;
  bool hasPeriodic_ = false;
  PhotoError lastError_ = PhotoError::None;
};

size_t formatPhotoMetadata(const RowPhoto &photo, const char *id, char *output, size_t size);
const char *photoErrorName(PhotoError error);
